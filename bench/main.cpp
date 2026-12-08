#include "bench/metrics.hpp"
#include "common/journal.hpp"
#include "common/net.hpp"
#include "common/protocol.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
constexpr int command_timeout_ms = 5000;
constexpr int probe_timeout_ms = 10000;

struct Options {
    int port = 0;
    int clients = 0;
    int probes = 50;
    std::string output = "results/bench.csv";
};

int positive_number(std::string_view text, std::string_view name) {
    int value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value <= 0) {
        throw std::runtime_error("invalid " + std::string(name));
    }
    return value;
}

Options parse_options(int argc, char** argv) {
    Options options;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string_view name = argv[i];
        const std::string_view value = argv[i + 1];
        if (name == "--port") options.port = positive_number(value, name);
        else if (name == "--clients") options.clients = positive_number(value, name);
        else if (name == "--probes") options.probes = positive_number(value, name);
        else if (name == "--out" && !value.empty()) options.output = value;
        else throw std::runtime_error("invalid option " + std::string(name));
    }
    if (argc % 2 == 0 || options.port == 0 || options.port > 65535 ||
        options.clients == 0 || options.clients > 10) {
        throw std::runtime_error("usage: bench --port N --clients 1..10 [--probes K] [--out FILE]");
    }
    return options;
}

class Socket {
public:
    Socket() : fd_(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) {
        if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "socket");
    }
    ~Socket() { ::close(fd_); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    int fd() const { return fd_; }

    void connect_to(int port) const {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = ::htons(static_cast<std::uint16_t>(port));
        address.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        if (::connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
            const int error = errno;
            if (error != EINPROGRESS && error != EINTR) {
                throw std::system_error(error, std::generic_category(), "connect");
            }
            wait_for_connection();
        }
        const int flags = ::fcntl(fd_, F_GETFL);
        if (flags < 0 || ::fcntl(fd_, F_SETFL, flags & ~O_NONBLOCK) < 0) {
            throw std::system_error(errno, std::generic_category(), "fcntl");
        }
        const timeval timeout{command_timeout_ms / 1000, 0};
        if (::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0) {
            throw std::system_error(errno, std::generic_category(), "SO_SNDTIMEO");
        }
    }

private:
    void wait_for_connection() const {
        const auto deadline = Clock::now() + milliseconds{command_timeout_ms};
        pollfd pending{fd_, POLLOUT, 0};
        for (;;) {
            const auto left = std::chrono::ceil<milliseconds>(deadline - Clock::now());
            if (left.count() <= 0) throw std::runtime_error("connect timeout");
            const int ready = ::poll(&pending, 1, static_cast<int>(left.count()));
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0) throw std::system_error(errno, std::generic_category(), "poll connect");
            if (ready != 0) break;
        }
        int socket_error = 0;
        socklen_t size = sizeof(socket_error);
        if (::getsockopt(fd_, SOL_SOCKET, SO_ERROR, &socket_error, &size) < 0) {
            throw std::system_error(errno, std::generic_category(), "SO_ERROR");
        }
        if (socket_error != 0) throw std::system_error(socket_error, std::generic_category(), "connect");
    }

    int fd_;
};

struct Reply {
    proto::Response response;
    Clock::duration elapsed{};
    std::string failure;
};

struct ClientRun {
    bench::ProbeTotals totals;
    std::vector<std::string> outcomes;
    Clock::time_point finished;
};

class Session {
public:
    Session(int port, int index) : id_("L" + std::to_string(index)),
        reader_(socket_.fd(), proto::kMaxResponse) {
        socket_.connect_to(port);
        const auto hello = exchange("HELLO", {}, command_timeout_ms);
        const auto& data = hello.response.data;
        if (!hello.failure.empty() || !hello.response.ok || data.size() != 4 ||
            data[0] != "HELLO" || data[1] != id_) {
            throw std::runtime_error(id_ + ": HELLO failed");
        }
        server_pid_ = positive_number(data[2], "server PID");
        journal::log(id_, "REQ:1", "HELLO", "OK");
    }

    pid_t server_pid() const { return server_pid_; }

    ClientRun probe(int count) {
        ClientRun run;
        run.outcomes.reserve(static_cast<std::size_t>(count));
        run.finished = Clock::now();
        for (int index = 0; index < count; ++index) {
            const auto token = id_ + "-" + std::to_string(req_id_ + 1);
            const auto reply = exchange("PROBE", {token}, probe_timeout_ms);
            run.finished = Clock::now();
            if (!reply.failure.empty()) {
                run.outcomes.push_back(reply.failure);
                break;  // Результат запиту невідомий, цей сеанс більше не використовуємо.
            }
            const auto& data = reply.response.data;
            if (!reply.response.ok) {
                run.outcomes.push_back("ERR:" + reply.response.err);
            } else if (data.size() == 2 && data[0] == "PROBE" && data[1] == token) {
                ++run.totals.successes;
                run.totals.successful_rtt += reply.elapsed;
                run.outcomes.emplace_back("OK");
            } else {
                run.outcomes.emplace_back("ERR:PROBE_REPLY");
            }
        }
        run.totals.errors = static_cast<std::uint64_t>(count) - run.totals.successes;
        return run;
    }

    void finish(const ClientRun& run) {
        for (std::size_t i = 0; i < run.outcomes.size(); ++i) {
            journal::log(id_, "REQ:" + std::to_string(i + 2), "PROBE", run.outcomes[i]);
        }
        if (usable_) {
            const auto reply = exchange("QUIT", {}, command_timeout_ms);
            const auto& data = reply.response.data;
            const bool bye = reply.failure.empty() && reply.response.ok &&
                             data.size() == 1 && data[0] == "BYE";
            journal::log(id_, "REQ:" + std::to_string(req_id_), "QUIT", bye ? "OK" : "ERR:QUIT");
        }
    }

private:
    Reply exchange(std::string_view operation, const std::vector<std::string>& args, int timeout) {
        const auto request = proto::make_req(++req_id_, id_, operation, args);
        const auto started = Clock::now();
        const auto deadline = started + milliseconds{timeout};
        if (!net::send_all(socket_.fd(), request)) return failed("ERR:SEND");

        std::string line;
        for (;;) {
            const auto left = std::chrono::ceil<milliseconds>(deadline - Clock::now());
            if (left.count() <= 0) return failed("TIMEOUT");
            const auto status = reader_.next(line, static_cast<int>(left.count()));
            const auto received = Clock::now();
            if (status == net::ReadStatus::Timeout || received > deadline) return failed("TIMEOUT");
            if (status == net::ReadStatus::Eof) return failed("EOF");
            if (status != net::ReadStatus::Line) return failed("ERR:READ");

            proto::Response response;
            if (proto::parse_response(line, response) && response.id == req_id_) {
                return {std::move(response), received - started, {}};
            }
            proto::Event event;
            if (!proto::parse_event(line, event)) return failed("ERR:FRAME");
        }
    }

    Reply failed(const char* reason) {
        usable_ = false;
        return {{}, {}, reason};
    }

    std::string id_;
    Socket socket_;
    net::LineReader reader_;
    std::uint64_t req_id_ = 0;
    pid_t server_pid_ = 0;
    bool usable_ = true;
};

bench::Metrics run_benchmark(const Options& options) {
    std::vector<std::unique_ptr<Session>> clients;
    for (int i = 1; i <= options.clients; ++i) {
        clients.push_back(std::make_unique<Session>(options.port, i));
        if (clients.back()->server_pid() != clients.front()->server_pid()) {
            throw std::runtime_error("HELLO returned different server PIDs");
        }
    }

    const auto server_pid = clients.front()->server_pid();
    const auto ticks_per_second = bench::cpu_ticks_per_second();
    std::promise<bool> release;
    const auto gate = release.get_future().share();
    std::vector<std::future<ClientRun>> workers;
    workers.reserve(clients.size());
    std::uint64_t cpu_before = 0;
    Clock::time_point started;
    try {
        for (auto& client : clients) {
            workers.push_back(std::async(std::launch::async,
                [gate, session = client.get(), count = options.probes] {
                    return gate.get() ? session->probe(count) : ClientRun{};
                }));
        }
        cpu_before = bench::read_cpu_ticks(server_pid);
        started = Clock::now();
    } catch (...) {
        release.set_value(false);
        throw;
    }
    release.set_value(true);

    bench::ProbeTotals totals;
    auto finished = started;
    std::vector<ClientRun> results;
    results.reserve(clients.size());
    for (auto& worker : workers) {
        auto& run = results.emplace_back(worker.get());
        totals.successes += run.totals.successes;
        totals.errors += run.totals.errors;
        totals.successful_rtt += run.totals.successful_rtt;
        finished = std::max(finished, run.finished);
    }
    const auto cpu_after = bench::read_cpu_ticks(server_pid);
    const auto ram_kb = bench::read_rss_kb(server_pid);
    const auto metrics = bench::summarize(options.clients, totals, finished - started,
                                           cpu_before, cpu_after, ticks_per_second, ram_kb);
    bench::append_metrics_csv(options.output, metrics);

    // Записи клієнта й QUIT виконуються після зняття вимірювань.
    for (std::size_t i = 0; i < clients.size(); ++i) clients[i]->finish(results[i]);
    return metrics;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const auto options = parse_options(argc, argv);
        const auto parent = std::filesystem::path(options.output).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent);
        std::filesystem::create_directories("logs");
        journal::init("logs/journal_bench.csv", "bench");
        const auto metrics = run_benchmark(options);
        std::printf("bench: N=%d S=%llu E=%llu -> %s\n", metrics.clients,
                    static_cast<unsigned long long>(metrics.successes),
                    static_cast<unsigned long long>(metrics.errors), options.output.c_str());
        return metrics.errors == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "bench: %s\n", error.what());
        return 1;
    }
}
