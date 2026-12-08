#include "server/helper_link.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

// У glibc 2.39 заголовок pidfd не задає C linkage для C++.
extern "C" {
#include <sys/pidfd.h>
}

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <initializer_list>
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
    if (close(fd) < 0) std::perror("helper: close");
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

std::string make_command(const std::string& sequence, std::string_view op,
                         const std::vector<std::string>& args) {
    std::vector<std::string> fields{"CMD", sequence, std::string(op)};
    fields.insert(fields.end(), args.begin(), args.end());
    return proto::make_line(fields);
}

std::string_view write_command(int fd, std::string_view command, Clock::time_point deadline) {
    const int events = poll_events(fd, POLLOUT, deadline);
    if (events == 0) return "TIMEOUT";
    if (events > 0 && (events & POLLERR)) return "EPIPE";
    if (events < 0 || !(events & POLLOUT)) return "ERR:HELPER_ERROR";

    // Канал має одного автора, а кадр у Linux вкладається в PIPE_BUF.
    if (net::write_all(fd, command)) return {};
    return errno == EPIPE ? "EPIPE" : "ERR:HELPER_ERROR";
}

std::string_view read_error(net::ReadStatus status) {
    if (status == net::ReadStatus::Eof) return "EOF";
    if (status == net::ReadStatus::Timeout) return "TIMEOUT";
    return "ERR:HELPER_ERROR";
}

std::string_view read_ack(net::LineReader& reader, Clock::time_point deadline, std::uint64_t seq,
                          proto::Response& response) {
    std::string line;
    const auto status = reader.next(line, milliseconds_left(deadline));
    if (status != net::ReadStatus::Line) return read_error(status);
    if (!proto::parse_response(line, response, "ACK") || response.id != seq) return "ERR:HELPER_ERROR";
    return {};
}

bool parse_count(std::string_view field, std::uint64_t& count) {
    if (field.empty()) return false;
    const char* end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, count);
    return result.ec == std::errc{} && result.ptr == end;
}

bool valid_tally_data(const std::vector<std::string>& data) {
    std::uint64_t remaining = 0;
    if (data.size() != 3 || !parse_count(data[0], remaining)) return false;
    if (data[1].empty()) return remaining == 0 && data[2].empty();

    const auto scores = proto::split(data[1], ',');
    const auto top3 = proto::split(data[2], ',');
    if (top3.size() != std::min<std::size_t>(3, scores.size())) return false;
    constexpr std::string_view id_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
    for (std::size_t i = 0; i < scores.size(); ++i) {
        const std::string_view score = scores[i];
        const auto separator = score.find('=');
        if (separator == std::string_view::npos || separator == 0 || separator > 16) return false;
        const auto id = score.substr(0, separator);
        std::uint64_t votes = 0;
        if (id.find_first_not_of(id_chars) != std::string_view::npos ||
            !parse_count(score.substr(separator + 1), votes) || votes > remaining) return false;
        if (i < top3.size() && id != top3[i]) return false;
        remaining -= votes;
    }
    return remaining == 0;
}

bool valid_success(std::string_view op, const std::vector<std::string>& args,
                   const std::vector<std::string>& data, pid_t child) {
    if (op == "PING") return data.size() == 2 && data[0] == "READY" && data[1] == std::to_string(child);
    if (op == "PROBE") return args.size() == 1 && data == args;
    if (op == "BEGIN" || op == "IDEA" || op == "VOTE") return data.empty();
    if (op == "TALLY") return valid_tally_data(data);
    if (op == "END") return data.size() == 1 && data[0] == "BYE";
    return false;
}

void log_helper(std::string_view ref, std::string_view op, std::string_view result) noexcept {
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
        const auto deadline = Clock::now();
        finish_child(child_pid_, deadline);
        finish_failed_child_locked(deadline);
    }
}

bool HelperLink::start(const std::string& tally_path, const std::vector<std::string>& args) {
    std::lock_guard<std::timed_mutex> lock(mutex_);
    if (alive_) return true;
    finish_failed_child_locked(Clock::now());
    reap_child(child_pid_, WNOHANG);
    if (child_pid_ > 0 || failed_child_pid_ > 0) return false;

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
        for (const int fd : {command[0], command[1], ack[0], ack[1]}) {
            if (close(fd) < 0 && errno != EINTR) _exit(127);
        }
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

    try {
        ack_reader_.emplace(ack_fd_, kMaxFrameSize);
        if (call_locked("PING", {}, Clock::now() + kPingTimeout).ok) {
            alive_ = true;
            return true;
        }
    } catch (...) {
        if (command_fd_ >= 0) fail_locked("CMD:1", "PING", "ERR:HELPER_ERROR");
        throw;
    }

    if (command_fd_ >= 0) fail_locked("CMD:1", "PING", "ERR:HELPER_ERROR");
    return false;
}

HelperLink::Reply HelperLink::call(std::string_view op, const std::vector<std::string>& args, int timeout_ms) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    std::unique_lock<std::timed_mutex> lock(mutex_, std::defer_lock);
    // Таймаут у черзі не псує обмін, який зараз виконує інший потік.
    if (timeout_ms <= 0 || !lock.try_lock_until(deadline) || Clock::now() >= deadline) {
        return {false, {}, "HELPER_ERROR"};
    }
    return call_locked(op, args, deadline);
}

HelperLink::Reply HelperLink::call_locked(std::string_view op, const std::vector<std::string>& args,
                                         Deadline deadline) {
    if (command_fd_ < 0) {
        reap_child(child_pid_, WNOHANG);
        return {false, {}, "HELPER_ERROR"};
    }
    if (sequence_ == std::numeric_limits<std::uint64_t>::max() ||
        op.empty() || !proto::is_valid_field(op) || !std::all_of(args.begin(), args.end(), proto::is_valid_field)) {
        return {false, {}, "HELPER_ERROR"};
    }

    const auto next_sequence = sequence_ + 1;
    const std::string sequence_text = std::to_string(next_sequence);
    const std::string command = make_command(sequence_text, op, args);
    if (command.size() > kMaxFrameSize) return {false, {}, "HELPER_ERROR"};

    const std::string ref = "CMD:" + sequence_text;
    const auto write_failure = write_command(command_fd_, command, deadline);
    if (!write_failure.empty()) return fail_locked(ref, op, write_failure);
    sequence_ = next_sequence;

    proto::Response response;
    std::string_view read_failure;
    try {
        read_failure = read_ack(*ack_reader_, deadline, sequence_, response);
        if (read_failure.empty() && response.ok && !valid_success(op, args, response.data, child_pid_)) {
            read_failure = "ERR:HELPER_ERROR";
        }
    } catch (...) {
        read_failure = "ERR:HELPER_ERROR";
    }
    if (!read_failure.empty()) return fail_locked(ref, op, read_failure);
    if (response.ok) {
        log_helper(ref, op, "OK");
    } else {
        if (response.err != "BAD_REQUEST" && response.err != "UNKNOWN_OP" && response.err != "DUPLICATE") {
            return fail_locked(ref, op, "ERR:HELPER_ERROR");
        }
        log_helper(ref, op, "ERR:" + response.err);
    }
    return {response.ok, std::move(response.data), std::move(response.err)};
}

bool HelperLink::alive() const {
    return alive_;
}

pid_t HelperLink::pid() const {
    std::lock_guard<std::timed_mutex> lock(mutex_);
    return alive_ ? child_pid_ : -1;
}

void HelperLink::stop() {
    std::lock_guard<std::timed_mutex> lock(mutex_);
    alive_ = false;
    const auto deadline = Clock::now() + kStopTimeout;
    try {
        if (command_fd_ >= 0) end_locked(deadline);
    } catch (...) {
        log_helper("-", "END", "ERR:HELPER_ERROR");
    }
    close_link_locked();
    finish_child(child_pid_, deadline);
    finish_failed_child_locked(deadline);
}

void HelperLink::end_locked(Deadline deadline) {
    std::string ref = "-";
    std::string_view failure = "ERR:HELPER_ERROR";
    if (sequence_ < std::numeric_limits<std::uint64_t>::max()) {
        const auto sequence_text = std::to_string(++sequence_);
        ref = "CMD:" + sequence_text;
        failure = write_command(command_fd_, make_command(sequence_text, "END", {}), deadline);
    }
    close_fd(command_fd_);

    if (failure.empty()) {
        proto::Response response;
        failure = read_ack(*ack_reader_, deadline, sequence_, response);
        if (failure.empty() && (!response.ok || !valid_success("END", {}, response.data, child_pid_))) {
            failure = "ERR:HELPER_ERROR";
        }
    }

    std::string line;
    for (;;) {
        const auto status = ack_reader_->next(line, milliseconds_left(deadline));
        if (status == net::ReadStatus::Eof) break;
        // Після ACK на END очікуємо лише EOF. Зайві рядки однаково дочитуємо.
        if (failure.empty()) failure = read_error(status);
        if (status != net::ReadStatus::Line) break;
    }
    log_helper(ref, "END", failure.empty() ? "OK" : failure);
}

HelperLink::Reply HelperLink::fail_locked(std::string_view ref, std::string_view op, std::string_view reason) {
    close_link_locked();
    reap_child(child_pid_, WNOHANG);
    if (child_pid_ > 0) {
        // Процес ще може завершитися після EOF. Очікування не затримує відповідь клієнту.
        failed_child_pid_ = child_pid_;
        try {
            failed_child_ = std::thread([this] {
                finish_child(failed_child_pid_, Clock::now() + kStopTimeout);
            });
            child_pid_ = -1;  // Цей PID тепер прибирає лише фоновий потік.
        } catch (...) {
            failed_child_pid_ = -1;
            log_helper("-", "HELPER_REAP", "ERR:HELPER_ERROR");
        }
    }
    log_helper(ref, op, reason);
    return {false, {}, "HELPER_ERROR"};
}

void HelperLink::close_link_locked() {
    alive_ = false;
    close_fd(command_fd_);
    ack_reader_.reset();
    close_fd(ack_fd_);
}

void HelperLink::finish_failed_child_locked(Deadline deadline) {
    if (failed_child_.joinable()) failed_child_.join();
    finish_child(failed_child_pid_, deadline);
}

void HelperLink::reap_child(pid_t& pid, int options) noexcept {
    if (pid <= 0) return;
    int status = 0;
    pid_t result;
    do {
        result = waitpid(pid, &status, options);
    } while (result < 0 && errno == EINTR);

    if (result == pid) {
        char details[80];
        if (WIFEXITED(status)) {
            std::snprintf(details, sizeof(details), "pid=%ld exit=%d", static_cast<long>(pid), WEXITSTATUS(status));
        } else if (WIFSIGNALED(status)) {
            std::snprintf(details, sizeof(details), "pid=%ld signal=%d", static_cast<long>(pid), WTERMSIG(status));
        } else {
            // waitpid може повідомити про зупинку трасованого процесу, який ще не завершився.
            return;
        }
        pid = -1;
        log_helper("-", "HELPER_DOWN", details);
    } else if (result < 0) {
        if (errno == ECHILD) pid = -1;
        else std::perror("helper: waitpid");
    }
}

void HelperLink::finish_child(pid_t& pid, Deadline deadline) noexcept {
    reap_child(pid, WNOHANG);
    if (pid <= 0) return;

    // EOF може прийти ще до завершення процесу. pidfd дозволяє дочекатися його в межах таймауту.
    if (milliseconds_left(deadline) > 0) {
        int process_fd;
        do {
            process_fd = pidfd_open(pid, 0);
        } while (process_fd < 0 && errno == EINTR);
        if (process_fd >= 0) {
            if (poll_events(process_fd, POLLIN, deadline) < 0) std::perror("helper: poll pidfd");
            close_fd(process_fd);
        }
        reap_child(pid, WNOHANG);
        if (pid <= 0) return;
    }

    if (kill(pid, SIGKILL) < 0 && errno != ESRCH) {
        std::perror("helper: kill");
        log_helper("-", "HELPER_STOP", "ERR:HELPER_ERROR");
    }
    // Навіть при відмові kill дочекатися самостійного виходу дитини має власник PID.
    reap_child(pid, 0);
}
