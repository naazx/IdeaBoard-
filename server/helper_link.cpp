#include "server/helper_link.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/pidfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <limits>
#include <utility>

#include "common/journal.hpp"
#include "common/protocol.hpp"

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kMaxFrameSize = 4096;
constexpr auto kPingTimeout = std::chrono::seconds(3);
constexpr auto kStopTimeout = std::chrono::seconds(3);

void close_fd(int& fd) {
    if (fd < 0) return;
    // У Linux close звільняє дескриптор навіть при EINTR. Повтор може закрити чужий fd.
    (void)close(fd);
    fd = -1;
}

bool make_pipe(int (&ends)[2]) {
    int result;
    do {
        result = pipe2(ends, O_CLOEXEC);
    } while (result < 0 && errno == EINTR);
    if (result < 0) return false;

    // Якщо стандартний дескриптор був закритий, pipe2 може видати його номер.
    // Переносимо такі кінці, щоб dup2 і подальший close були безпечними.
    for (int& fd : ends) {
        if (fd > STDERR_FILENO) continue;
        int moved;
        do {
            moved = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        } while (moved < 0 && errno == EINTR);
        if (moved < 0) {
            const int error = errno;
            close_fd(ends[0]);
            close_fd(ends[1]);
            errno = error;
            return false;
        }
        close_fd(fd);
        fd = moved;
    }
    return true;
}

bool redirect(int source, int target) {
    int result;
    do {
        result = dup2(source, target);
    } while (result < 0 && errno == EINTR);
    return result >= 0;
}

int milliseconds_left(Clock::time_point deadline) {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    return left.count() > 0 ? static_cast<int>(left.count()) : 0;
}

int poll_events(int fd, short events, Clock::time_point deadline) {
    pollfd descriptor{fd, events, 0};
    for (;;) {
        const int left = milliseconds_left(deadline);
        if (left == 0) return 0;
        const int result = poll(&descriptor, 1, left);
        if (result < 0 && errno == EINTR) continue;
        return result > 0 ? descriptor.revents : result;
    }
}

void log_helper(std::string_view ref, std::string_view op, std::string_view result) {
    // journal.cpp додається в окремій гілці команди й потрапляє в спільну бібліотеку через CMake.
#if __has_include("common/journal.cpp")
    try {
        journal::log("-", ref, op, result);
        return;
    } catch (...) {
        std::fputs("helper: could not write to the journal\n", stderr);
    }
#endif
    if (result != "OK") {
        std::fprintf(stderr, "helper: %.*s %.*s %.*s\n", static_cast<int>(ref.size()), ref.data(),
                     static_cast<int>(op.size()), op.data(), static_cast<int>(result.size()), result.data());
    }
}

}  // namespace

HelperLink::~HelperLink() {
    try {
        stop();
    } catch (...) {
        close_link_locked();
        finish_child(child_pid_, Clock::now());
        if (failed_child_.joinable()) failed_child_.join();
    }
}

bool HelperLink::start(const std::string& tally_path, const std::vector<std::string>& args) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (command_fd_ >= 0) return true;
    if (failed_child_.joinable()) failed_child_.join();
    reap_child(child_pid_, WNOHANG);
    if (child_pid_ > 0) return false;

    std::vector<std::string> arguments{tally_path};
    arguments.insert(arguments.end(), args.begin(), args.end());
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (auto& arg : arguments) argv.push_back(arg.data());
    argv.push_back(nullptr);
    char* const* child_argv = argv.data();
    const char* child_path = child_argv[0];

    // Сигнали зупинки сервер обробляє через sigwait. Tally має отримувати їх напряму.
    sigset_t unblock;
    if (sigemptyset(&unblock) < 0 || sigaddset(&unblock, SIGINT) < 0 || sigaddset(&unblock, SIGTERM) < 0) {
        log_helper("-", "HELPER_START", "ERR:HELPER_ERROR");
        return false;
    }

    int command[2]{-1, -1};
    int ack[2]{-1, -1};
    if (!make_pipe(command) || !make_pipe(ack)) {
        const int error = errno;
        close_fd(command[0]);
        close_fd(command[1]);
        errno = error;
        std::perror("helper: pipe setup");
        log_helper("-", "HELPER_PIPE", "ERR:HELPER_ERROR");
        return false;
    }

    const pid_t child = fork();
    const int fork_error = child < 0 ? errno : 0;
    if (child == 0) {
        if (!redirect(command[0], STDIN_FILENO) || !redirect(ack[1], STDOUT_FILENO)) _exit(127);
        close_fd(command[0]);
        close_fd(command[1]);
        close_fd(ack[0]);
        close_fd(ack[1]);
        if (sigprocmask(SIG_UNBLOCK, &unblock, nullptr) < 0) _exit(127);
        execv(child_path, child_argv);
        _exit(127);
    }

    close_fd(command[0]);
    close_fd(ack[1]);
    if (child < 0) {
        close_fd(command[1]);
        close_fd(ack[0]);
        errno = fork_error;
        std::perror("helper: fork");
        log_helper("-", "HELPER_FORK", "ERR:HELPER_ERROR");
        return false;
    }

    child_pid_ = child;
    command_fd_ = command[1];
    ack_fd_ = ack[0];
    sequence_ = 0;
    ack_reader_.emplace(ack_fd_, kMaxFrameSize);

    const Reply reply = call_locked("PING", {}, Clock::now() + kPingTimeout);
    if (reply.ok && reply.data.size() == 2 && reply.data[0] == "READY" &&
        reply.data[1] == std::to_string(child_pid_)) {
        return true;
    }

    if (command_fd_ >= 0) fail_locked("CMD:1", "PING", "ERR:HELPER_ERROR");
    return false;
}

HelperLink::Reply HelperLink::call(std::string_view op, const std::vector<std::string>& args, int timeout_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    return call_locked(op, args, Clock::now() + std::chrono::milliseconds(timeout_ms));
}

HelperLink::Reply HelperLink::call_locked(std::string_view op, const std::vector<std::string>& args,
                                         Deadline deadline) {
    if (command_fd_ < 0 || sequence_ == std::numeric_limits<std::uint64_t>::max() ||
        op.empty() || !proto::is_valid_field(op) || !std::all_of(args.begin(), args.end(), proto::is_valid_field)) {
        return {false, {}, "HELPER_ERROR"};
    }

    const auto next_sequence = sequence_ + 1;
    const std::string sequence_text = std::to_string(next_sequence);
    std::vector<std::string> fields{"CMD", sequence_text, std::string(op)};
    fields.insert(fields.end(), args.begin(), args.end());
    const std::string command = proto::make_line(fields);
    if (command.size() > kMaxFrameSize) return {false, {}, "HELPER_ERROR"};

    const std::string ref = "CMD:" + sequence_text;
    const int events = poll_events(command_fd_, POLLOUT, deadline);
    if (events == 0) return fail_locked(ref, op, "TIMEOUT");
    if (events > 0 && (events & POLLERR)) return fail_locked(ref, op, "EPIPE");
    if (events < 0 || !(events & POLLOUT)) return fail_locked(ref, op, "ERR:HELPER_ERROR");

    // Канал має одного автора, а кадр у Linux вкладається в PIPE_BUF.
    if (!net::write_all(command_fd_, command)) {
        const int error = errno;
        return fail_locked(ref, op, error == EPIPE ? "EPIPE" : "ERR:HELPER_ERROR");
    }
    sequence_ = next_sequence;

    std::string line;
    const auto status = ack_reader_->next(line, milliseconds_left(deadline));
    if (status == net::ReadStatus::Eof) return fail_locked(ref, op, "EOF");
    if (status == net::ReadStatus::Timeout) return fail_locked(ref, op, "TIMEOUT");
    proto::Response response;
    if (status != net::ReadStatus::Line || !proto::parse_response(line, response, "ACK") ||
        response.id != sequence_) {
        return fail_locked(ref, op, "ERR:HELPER_ERROR");
    }

    if (!response.ok) {
        if (response.err != "BAD_REQUEST" && response.err != "UNKNOWN_OP" && response.err != "DUPLICATE") {
            return fail_locked(ref, op, "ERR:HELPER_ERROR");
        }
        log_helper(ref, op, "ERR:" + response.err);
    } else {
        log_helper(ref, op, "OK");
    }
    return {response.ok, std::move(response.data), std::move(response.err)};
}

bool HelperLink::alive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return command_fd_ >= 0;
}

pid_t HelperLink::pid() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return child_pid_;
}

void HelperLink::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto deadline = Clock::now() + kStopTimeout;
    if (command_fd_ >= 0) call_locked("END", {}, deadline);
    close_fd(command_fd_);

    if (ack_reader_) {
        std::string line;
        while (milliseconds_left(deadline) > 0 &&
               ack_reader_->next(line, milliseconds_left(deadline)) == net::ReadStatus::Line) {
        }
    }
    close_link_locked();
    finish_child(child_pid_, deadline);
    if (failed_child_.joinable()) failed_child_.join();
}

HelperLink::Reply HelperLink::fail_locked(std::string_view ref, std::string_view op, std::string_view reason) {
    close_link_locked();
    reap_child(child_pid_, WNOHANG);
    if (child_pid_ > 0) {
        // Процес ще може завершитися після EOF. Очікування не затримує відповідь клієнту.
        try {
            failed_child_ = std::thread([child = child_pid_]() mutable {
                finish_child(child, Clock::now() + kStopTimeout);
            });
            child_pid_ = -1;  // Цей PID тепер прибирає лише фоновий потік.
        } catch (...) {
            finish_child(child_pid_, Clock::now());
        }
    }
    log_helper(ref, op, reason);
    return {false, {}, "HELPER_ERROR"};
}

void HelperLink::close_link_locked() {
    close_fd(command_fd_);
    ack_reader_.reset();
    close_fd(ack_fd_);
}

void HelperLink::reap_child(pid_t& pid, int options) {
    if (pid <= 0) return;
    pid_t result;
    do {
        result = waitpid(pid, nullptr, options);
    } while (result < 0 && errno == EINTR);
    if (result == pid || (result < 0 && errno == ECHILD)) pid = -1;
}

void HelperLink::finish_child(pid_t& pid, Deadline deadline) {
    reap_child(pid, WNOHANG);
    if (pid <= 0) return;

    // EOF може прийти ще до завершення процесу. pidfd дозволяє дочекатися його в межах таймауту.
    if (milliseconds_left(deadline) > 0) {
        int process_fd;
        do {
            process_fd = pidfd_open(pid, 0);
        } while (process_fd < 0 && errno == EINTR);
        if (process_fd >= 0) {
            poll_events(process_fd, POLLIN, deadline);
            close_fd(process_fd);
        }
        reap_child(pid, WNOHANG);
        if (pid <= 0) return;
    }

    if (kill(pid, SIGKILL) == 0 || errno == ESRCH) {
        reap_child(pid, 0);
    } else {
        log_helper("-", "HELPER_STOP", "ERR:HELPER_ERROR");
    }
}
