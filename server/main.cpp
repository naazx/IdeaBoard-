// Власник: Назар.
// BoardServer: аргументи, запуск tally, TCP-сервер на 127.0.0.1, потік на кожне з'єднання,
// зупинка за SIGINT/SIGTERM. Протокол — README §5, синхронізація — §7.
//
//   ./build/server --port 50707 [--tally ./build/tally] [--logs logs] [--results results]
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "common/journal.hpp"
#include "common/protocol.hpp"
#include "server/board.hpp"
#include "server/connection.hpp"
#include "server/helper_link.hpp"
#include "server/phase_timer.hpp"

namespace {

struct Options {
    int port = 0;
    std::string tally_path;   // порожній — ./tally поруч із сервером
    std::string logs_dir = "logs";
    std::string results_dir = "results";
};

void usage() {
    std::fprintf(stderr, "usage: server --port N [--tally PATH] [--logs DIR] [--results DIR]\n");
}

bool parse_args(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (i + 1 >= argc) return false;   // кожен ключ має значення
        std::string v = argv[++i];
        if (a == "--port") {
            char* end = nullptr;
            long p = std::strtol(v.c_str(), &end, 10);
            if (*end != '\0' || p < 1 || p > 65535) return false;
            o.port = static_cast<int>(p);
        } else if (a == "--tally") {
            o.tally_path = v;
        } else if (a == "--logs") {
            o.logs_dir = v;
        } else if (a == "--results") {
            o.results_dir = v;
        } else {
            return false;
        }
    }
    return o.port != 0;
}

// Каталог, де лежить сам сервер (/proc/self/exe), щоб за замовчуванням знайти ./tally поруч.
std::string self_dir() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    std::string path(buf, static_cast<std::size_t>(n));
    std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

bool ensure_dir(const std::string& dir) {
    if (mkdir(dir.c_str(), 0755) == 0 || errno == EEXIST) return true;
    std::fprintf(stderr, "server: mkdir %s: %s\n", dir.c_str(), std::strerror(errno));
    return false;
}

// socket + bind(127.0.0.1:port) + listen. Повертає дескриптор або -1.
int open_listener(int port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);   // CLOEXEC: tally не успадкує сокет
    if (fd < 0) {
        std::perror("server: socket");
        return -1;
    }
    int yes = 1;
    // Дозволяє одразу перезапустити сервер на тому ж порту (без очікування TIME_WAIT).
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0) std::perror("server: SO_REUSEADDR");

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));   // порт у мережевому порядку байтів
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);          // лише loopback, не 0.0.0.0

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::perror("server: bind");
        close(fd);
        return -1;
    }
    if (listen(fd, static_cast<int>(kMaxConnections)) < 0) {
        std::perror("server: listen");
        close(fd);
        return -1;
    }
    return fd;
}

// Лічильник живих потоків з'єднань: під час зупинки чекаємо, поки всі завершаться.
std::mutex g_threads_mtx;
std::condition_variable g_threads_cv;
int g_threads = 0;

std::atomic<bool> g_stopping{false};

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) {
        usage();
        return 2;
    }
    if (opt.tally_path.empty()) opt.tally_path = self_dir() + "/tally";
    if (!ensure_dir(opt.logs_dir) || !ensure_dir(opt.results_dir)) return 1;

    // Запис у закритий сокет або pipe не повинен вбивати сервер: обробляємо EPIPE (README §6.1).
    signal(SIGPIPE, SIG_IGN);

    // SIGINT/SIGTERM блокуємо в усіх потоках (маска успадковується), а приймає їх лише один
    // окремий потік через sigwait — так у звичайному коді, а не в асинхронному обробнику.
    sigset_t stop_signals;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);

    journal::init(opt.logs_dir + "/journal_server.csv", "server");
    journal::log("-", "-", "SERVER_UP", "pid=" + std::to_string(getpid()) + " port=" + std::to_string(opt.port));
    std::fprintf(stderr, "server: pid %d, port %d\n", getpid(), opt.port);

    int listen_fd = open_listener(opt.port);
    if (listen_fd < 0) return 1;

    // Помічник: pipe2 + fork + exec (HelperLink — Арсен). Якщо не запустився, сервер працює далі,
    // а PROBE/RESULTS повертатимуть HELPER_ERROR (README §6.3).
    HelperLink helper;
    if (helper.start(opt.tally_path, {"--results", opt.results_dir, "--logs", opt.logs_dir})) {
        journal::log("-", "-", "HELPER_UP", "pid=" + std::to_string(helper.pid()));
        std::fprintf(stderr, "server: tally pid %d\n", helper.pid());
    } else {
        journal::log("-", "-", "HELPER_UP", "ERR:HELPER_ERROR");
        std::fprintf(stderr, "server: tally не запустився (%s)\n", opt.tally_path.c_str());
    }

    board::Board board;
    Registry registry;
    ServerContext ctx{board, helper, registry, nullptr};
    PhaseTimer timer(
        board, [&ctx](const std::vector<board::Transition>& fired) { broadcast_transitions(ctx, fired); },
        [&ctx] { run_tally(ctx); });
    ctx.timer = &timer;
    timer.start();

    std::thread signal_thread([&stop_signals, listen_fd] {
        int sig = 0;
        sigwait(&stop_signals, &sig);
        g_stopping = true;
        shutdown(listen_fd, SHUT_RDWR);   // accept() у головному потоці поверне помилку
    });
    signal_thread.detach();

    // ---- головний цикл: приймаємо клієнтів ----
    std::uint64_t next_number = 1;
    while (!g_stopping) {
        int fd = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) {
            if (g_stopping) break;
            if (errno == EINTR || errno == ECONNABORTED) continue;
            std::perror("server: accept");
            if (errno == EMFILE || errno == ENFILE) continue;   // тимчасово немає дескрипторів
            break;
        }

        // Повільний клієнт, який не читає, не повинен назавжди блокувати розсилку подій.
        timeval tv{2, 0};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        auto conn = std::make_shared<Connection>(fd, next_number++);
        if (!registry.add(conn)) {
            conn->send_line(proto::make_err(0, proto::Err::BUSY));   // понад 16 з'єднань
            journal::log("-", "-", "TCP", "ERR:BUSY");
            continue;   // conn знищиться тут і закриє сокет
        }
        journal::log("-", "-", "TCP", "CONNECT #" + std::to_string(conn->number()));

        {
            std::lock_guard<std::mutex> lk(g_threads_mtx);
            ++g_threads;
        }
        std::thread([&ctx, conn] {
            serve_connection(ctx, conn);
            std::lock_guard<std::mutex> lk(g_threads_mtx);
            --g_threads;
            g_threads_cv.notify_all();
        }).detach();
    }

    // ---- коректне завершення ----
    std::fprintf(stderr, "server: зупинка\n");
    journal::log("-", "-", "SERVER_DOWN", "stopping");
    close(listen_fd);
    registry.shutdown_all();   // усі потоки з'єднань отримають EOF і вийдуть
    {
        std::unique_lock<std::mutex> lk(g_threads_mtx);
        g_threads_cv.wait(lk, [] { return g_threads == 0; });
    }
    timer.stop();
    helper.stop();   // END, закрити канали, waitpid
    journal::log("-", "-", "SERVER_DOWN", "OK");
    return 0;
}
