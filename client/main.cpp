#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "client/command.hpp"
#include "common/journal.hpp"
#include "common/net.hpp"
#include "common/protocol.hpp"

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    int port = 0;
    std::string id;
    std::string script;
};

struct Shared {
    std::mutex m;
    std::condition_variable cv;
    bool have_res = false;
    proto::Response res;
    client::EventLog events;
    bool closed = false;
};

std::mutex g_out;
std::string g_id;

void jlog(std::string_view ref, std::string_view op, std::string_view result) {
    try {
        journal::log(g_id, ref, op, result);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "client: %s\n", e.what());
    }
}

bool open_journal(const std::string& id) {
    if (mkdir("logs", 0755) != 0 && errno != EEXIST) {
        std::fprintf(stderr, "client: mkdir logs: %s\n", std::strerror(errno));
        return false;
    }
    try {
        journal::init("logs/journal_client_" + id + ".csv", "client");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "client: %s\n", e.what());
        return false;
    }
    return true;
}

const char* close_reason(net::ReadStatus st) {
    switch (st) {
        case net::ReadStatus::Eof: return "EOF";
        case net::ReadStatus::TooLong: return "ERR:TOO_LONG";
        default: return "ERR:READ";
    }
}

void print_line(const char* prefix, const std::string& line) {
    std::lock_guard<std::mutex> lk(g_out);
    std::fputs(prefix, stdout);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void usage() { std::fprintf(stderr, "usage: client --port N --id ID [--script FILE]\n"); }

bool parse_args(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (i + 1 >= argc) return false;
        std::string v = argv[++i];
        if (a == "--port") {
            char* end = nullptr;
            errno = 0;
            long p = std::strtol(v.c_str(), &end, 10);
            if (errno != 0 || end == v.c_str() || *end != '\0' || p < 1 || p > 65535) return false;
            o.port = static_cast<int>(p);
        } else if (a == "--id") {
            o.id = v;
        } else if (a == "--script") {
            o.script = v;
        } else {
            return false;
        }
    }
    return o.port != 0 && !o.id.empty();
}

int connect_loopback(int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        std::fprintf(stderr, "client: socket: %s\n", std::strerror(errno));
        return -1;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    while (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        if (errno == EINTR) continue;
        int e = errno;
        std::fprintf(stderr, "client: connect 127.0.0.1:%d: %s\n", port, std::strerror(e));
        close(s);
        return -1;
    }
    return s;
}

void reader_loop(int sock, Shared& sh) {
    net::LineReader reader(sock, proto::kMaxResponse);
    std::string line;
    while (true) {
        net::ReadStatus st = reader.next(line);
        if (st != net::ReadStatus::Line) {
            jlog("-", "TCP", close_reason(st));
            if (st == net::ReadStatus::TooLong) std::fprintf(stderr, "client: line from server is too long\n");
            if (st == net::ReadStatus::Error) std::fprintf(stderr, "client: read: %s\n", std::strerror(errno));
            break;
        }
        print_line("< ", line);

        proto::Response res;
        proto::Event ev;
        if (proto::parse_response(line, res)) {
            std::lock_guard<std::mutex> lk(sh.m);
            if (res.ok && res.data.size() >= 4 && res.data[0] == "HELLO") sh.events.set_phase(res.data[3]);
            sh.res = std::move(res);
            sh.have_res = true;
            sh.cv.notify_all();
        } else if (proto::parse_event(line, ev)) {
            jlog("EVT", ev.type, ev.data.empty() ? "-" : ev.data[0]);
            std::lock_guard<std::mutex> lk(sh.m);
            sh.events.add(ev.type, ev.data);
            sh.cv.notify_all();
        } else {
            std::fprintf(stderr, "client: unrecognized line from server\n");
        }
    }
    std::lock_guard<std::mutex> lk(sh.m);
    sh.closed = true;
    sh.cv.notify_all();
}

enum class Outcome { Ok, Err, Timeout, Closed };

class Session {
public:
    Session(int sock, std::string id, Shared& sh) : sock_(sock), id_(std::move(id)), sh_(sh) {}

    Outcome request(const std::string& op, const std::vector<std::string>& args) {
        std::uint64_t rid = ++next_id_;
        std::string err;
        Outcome o = exchange(rid, op, args, err);
        jlog("REQ:" + std::to_string(rid), op, result_text(o, err));
        return o;
    }

    bool wait_event(const client::Wait& w, bool& closed) {
        std::unique_lock<std::mutex> lk(sh_.m);
        auto deadline = Clock::now() + std::chrono::milliseconds(w.timeout_ms);
        sh_.cv.wait_until(lk, deadline, [&] { return sh_.events.matches(w) || sh_.closed; });
        closed = sh_.closed;
        return sh_.events.matches(w);
    }

private:
    static std::string result_text(Outcome o, const std::string& err) {
        switch (o) {
            case Outcome::Ok: return "OK";
            case Outcome::Err: return "ERR:" + err;
            case Outcome::Timeout: return "TIMEOUT";
            default: return "ERR:CLOSED";
        }
    }

    Outcome exchange(std::uint64_t rid, const std::string& op, const std::vector<std::string>& args, std::string& err) {
        std::string line = proto::make_req(rid, id_, op, args);
        print_line("> ", line.substr(0, line.size() - 1));

        std::unique_lock<std::mutex> lk(sh_.m);
        sh_.have_res = false;
        if (sh_.closed) return Outcome::Closed;
        lk.unlock();
        if (!net::send_all(sock_, line)) {
            std::fprintf(stderr, "client: send: %s\n", std::strerror(errno));
            return Outcome::Closed;
        }
        lk.lock();

        auto deadline = Clock::now() + std::chrono::milliseconds(client::reply_timeout_ms(op));
        bool got = sh_.cv.wait_until(lk, deadline, [&] { return (sh_.have_res && sh_.res.id == rid) || sh_.closed; });
        if (sh_.have_res && sh_.res.id == rid) {
            if (sh_.res.ok) return Outcome::Ok;
            err = sh_.res.err;
            return Outcome::Err;
        }
        if (got) return Outcome::Closed;
        lk.unlock();
        print_line("! ", "TIMEOUT " + std::to_string(rid));
        return Outcome::Timeout;
    }

    int sock_;
    std::string id_;
    Shared& sh_;
    std::uint64_t next_id_ = 0;
};

int run(Session& s, std::istream& in) {
    if (s.request("HELLO", {}) != Outcome::Ok) {
        std::fprintf(stderr, "client: HELLO failed\n");
        return 1;
    }

    std::string raw;
    while (std::getline(in, raw)) {
        std::string_view line = client::trim(raw);
        if (line.empty() || line[0] == '#') continue;

        if (line == "@quit_hard") return -1;

        if (line[0] == '@') {
            client::Wait w;
            if (!client::parse_wait(line, w)) {
                std::fprintf(stderr, "client: bad directive: %s\n", raw.c_str());
                return 1;
            }
            bool closed = false;
            if (s.wait_event(w, closed)) continue;
            if (closed) {
                std::fprintf(stderr, "client: connection closed while waiting for %s\n", w.type.c_str());
                return 1;
            }
            std::fprintf(stderr, "client: @wait %s%s%s timed out\n", w.type.c_str(), w.arg.empty() ? "" : " ", w.arg.c_str());
            return 2;
        }

        client::Cmd cmd;
        if (!client::to_request(line, cmd)) continue;
        Outcome o = s.request(cmd.op, cmd.args);
        if (cmd.op == "QUIT" && o == Outcome::Ok) return 0;
        if (o == Outcome::Closed) {
            std::fprintf(stderr, "client: connection closed by server\n");
            return 1;
        }
    }

    Outcome o = s.request("QUIT", {});
    return o == Outcome::Ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) {
        usage();
        return 1;
    }

    std::ifstream file;
    if (!opt.script.empty()) {
        file.open(opt.script);
        if (!file) {
            std::fprintf(stderr, "client: cannot open script %s\n", opt.script.c_str());
            return 1;
        }
    }

    g_id = opt.id;
    if (!open_journal(opt.id)) return 1;
    jlog("-", "CLIENT_UP", "pid=" + std::to_string(getpid()) + " port=" + std::to_string(opt.port));

    int sock = connect_loopback(opt.port);
    if (sock < 0) {
        jlog("-", "TCP", "ERR:CONNECT");
        jlog("-", "CLIENT_DOWN", "exit=1");
        return 1;
    }
    jlog("-", "TCP", "CONNECT");

    Shared sh;
    std::thread reader(reader_loop, sock, std::ref(sh));
    Session session(sock, opt.id, sh);

    int code = run(session, opt.script.empty() ? std::cin : static_cast<std::istream&>(file));
    jlog("-", "TCP", code == -1 ? "QUIT_HARD" : "DISCONNECT");
    if (code == -1) code = 0;

    shutdown(sock, SHUT_RDWR);
    reader.join();
    close(sock);
    jlog("-", "CLIENT_DOWN", "exit=" + std::to_string(code));
    return code;
}
