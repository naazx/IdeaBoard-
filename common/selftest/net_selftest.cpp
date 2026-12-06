#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "common/net.hpp"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                \
        }                                                              \
    } while (0)

using net::LineReader;
using net::ReadStatus;
using Clock = std::chrono::steady_clock;

struct Pair {
    int a = -1;
    int b = -1;
    Pair() {
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
            a = sv[0];
            b = sv[1];
        }
    }
    ~Pair() {
        if (a >= 0) close(a);
        if (b >= 0) close(b);
    }
    void close_b() {
        close(b);
        b = -1;
    }
};

static long elapsed_ms(Clock::time_point t0) {
    return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
}

static void test_two_lines_one_write() {
    Pair p;
    CHECK(net::send_all(p.b, "RES;1;OK;HELLO;A;4121;IDLE\nEVT;PHASE;IDEAS;20000\n"));
    LineReader r(p.a, 4096);
    std::string line;
    CHECK(r.next(line, 1000) == ReadStatus::Line);
    CHECK(line == "RES;1;OK;HELLO;A;4121;IDLE");
    CHECK(r.next(line, 0) == ReadStatus::Line);
    CHECK(line == "EVT;PHASE;IDEAS;20000");
    CHECK(r.next(line, 0) == ReadStatus::Timeout);
}

static void test_fragments() {
    Pair p;
    std::thread w([&] {
        const char* parts[] = {"REQ;3;A;AD", "D;I1;Зроб", "ити темну тему\nREQ", ";4;A;LIST\n"};
        for (const char* part : parts) {
            net::send_all(p.b, part);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });
    LineReader r(p.a, 512);
    std::string line;
    CHECK(r.next(line, 2000) == ReadStatus::Line);
    CHECK(line == "REQ;3;A;ADD;I1;Зробити темну тему");
    CHECK(r.next(line, 2000) == ReadStatus::Line);
    CHECK(line == "REQ;4;A;LIST");
    w.join();
}

static void test_crlf() {
    Pair p;
    CHECK(net::send_all(p.b, "REQ;1;A;HELLO\r\n\r\nx\r\r\n"));
    LineReader r(p.a, 512);
    std::string line;
    CHECK(r.next(line) == ReadStatus::Line);
    CHECK(line == "REQ;1;A;HELLO");
    CHECK(r.next(line) == ReadStatus::Line);
    CHECK(line.empty());
    CHECK(r.next(line) == ReadStatus::Line);
    CHECK(line == "x\r");
}

static void test_max_line() {
    {
        Pair p;
        std::string ok(511, 'x');
        CHECK(net::send_all(p.b, ok + "\n"));
        LineReader r(p.a, 512);
        std::string line;
        CHECK(r.next(line, 1000) == ReadStatus::Line);
        CHECK(line.size() == 511);
    }
    {
        Pair p;
        CHECK(net::send_all(p.b, std::string(512, 'x')));
        LineReader r(p.a, 512);
        std::string line;
        CHECK(r.next(line, 1000) == ReadStatus::TooLong);
    }
    {
        Pair p;
        CHECK(net::send_all(p.b, std::string(512, 'x') + "\n"));
        LineReader r(p.a, 512);
        std::string line;
        CHECK(r.next(line, 1000) == ReadStatus::TooLong);
    }
    {
        Pair p;
        CHECK(net::send_all(p.b, "short\n" + std::string(600, 'x')));
        LineReader r(p.a, 512);
        std::string line;
        CHECK(r.next(line, 1000) == ReadStatus::Line);
        CHECK(line == "short");
        CHECK(r.next(line, 1000) == ReadStatus::TooLong);
    }
}

static void test_timeout_no_data() {
    Pair p;
    LineReader r(p.a, 512);
    std::string line;
    auto t0 = Clock::now();
    CHECK(r.next(line, 100) == ReadStatus::Timeout);
    long ms = elapsed_ms(t0);
    CHECK(ms >= 95 && ms < 1000);
}

static void test_deadline_whole_line() {
    Pair p;
    std::atomic<bool> stop{false};
    std::thread w([&] {
        for (int i = 0; i < 10 && !stop; ++i) {
            net::send_all(p.b, "x");
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
    });
    LineReader r(p.a, 512);
    std::string line;
    auto t0 = Clock::now();
    CHECK(r.next(line, 200) == ReadStatus::Timeout);
    long ms = elapsed_ms(t0);
    CHECK(ms >= 195 && ms < 400);
    stop = true;
    w.join();
}

static void test_eof() {
    {
        Pair p;
        CHECK(net::send_all(p.b, "RES;8;OK;BYE\npartial"));
        p.close_b();
        LineReader r(p.a, 512);
        std::string line;
        CHECK(r.next(line) == ReadStatus::Line);
        CHECK(line == "RES;8;OK;BYE");
        CHECK(r.next(line) == ReadStatus::Eof);
    }
    {
        Pair p;
        p.close_b();
        LineReader r(p.a, 512);
        std::string line;
        CHECK(r.next(line, 1000) == ReadStatus::Eof);
    }
}

static void test_error() {
    LineReader r(-1, 512);
    std::string line;
    CHECK(r.next(line) == ReadStatus::Error);
}

static void test_send_all_big() {
    Pair p;
    std::string big(1 << 20, 'a');
    for (std::size_t i = 4095; i < big.size(); i += 4096) big[i] = '\n';
    std::size_t got_lines = 0;
    bool all_ok = true;
    std::thread rd([&] {
        LineReader r(p.a, 4096);
        std::string line;
        while (r.next(line, 5000) == ReadStatus::Line) {
            if (line.size() != 4095) all_ok = false;
            ++got_lines;
        }
    });
    CHECK(net::send_all(p.b, big));
    p.close_b();
    rd.join();
    CHECK(got_lines == big.size() / 4096);
    CHECK(all_ok);
}

static void test_write_all_pipe() {
    int fd[2];
    CHECK(pipe(fd) == 0);
    std::string data;
    for (int i = 1; i <= 2000; ++i) data += "ACK;" + std::to_string(i) + ";OK\n";
    int count = 0;
    bool order_ok = true;
    std::thread rd([&] {
        LineReader r(fd[0], 4096);
        std::string line;
        while (r.next(line, 5000) == ReadStatus::Line) {
            ++count;
            if (line != "ACK;" + std::to_string(count) + ";OK") order_ok = false;
        }
    });
    CHECK(net::write_all(fd[1], data));
    close(fd[1]);
    rd.join();
    close(fd[0]);
    CHECK(count == 2000);
    CHECK(order_ok);
}

static void test_send_to_closed() {
    Pair p;
    close(p.a);
    p.a = -1;
    bool ok = true;
    for (int i = 0; i < 3 && ok; ++i) ok = net::send_all(p.b, "EVT;PHASE;CLOSED;0\n");
    CHECK(!ok);

    int fd[2];
    CHECK(pipe(fd) == 0);
    close(fd[0]);
    signal(SIGPIPE, SIG_IGN);
    CHECK(!net::write_all(fd[1], "CMD;1;PING\n"));
    close(fd[1]);
}

int main() {
    test_two_lines_one_write();
    test_fragments();
    test_crlf();
    test_max_line();
    test_timeout_no_data();
    test_deadline_whole_line();
    test_eof();
    test_error();
    test_send_all_big();
    test_write_all_pipe();
    test_send_to_closed();
    if (failures > 0) {
        std::fprintf(stderr, "net_selftest: %d FAIL\n", failures);
        return 1;
    }
    std::printf("net_selftest: OK\n");
    return 0;
}
