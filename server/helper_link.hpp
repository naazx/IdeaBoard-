// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Арсен. Реалізація — у server/helper_link.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <sys/types.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "common/net.hpp"

class HelperLink {
public:
    struct Reply {
        bool ok = false;
        std::vector<std::string> data;   // поля після OK
        std::string err;                 // код помилки tally або "HELPER_ERROR"
    };

    ~HelperLink();
    bool  start(const std::string& tally_path, const std::vector<std::string>& args); // pipe2+fork+exec+PING
    Reply call(std::string_view op, const std::vector<std::string>& args, int timeout_ms);
    bool  alive() const;
    pid_t pid() const;
    void  stop();                        // END, закрити кінці, waitpid; можна викликати повторно

private:
    using Deadline = std::chrono::steady_clock::time_point;

    Reply call_locked(std::string_view op, const std::vector<std::string>& args, Deadline deadline);
    Reply fail_locked(std::string_view ref, std::string_view op, std::string_view reason);
    void end_locked(Deadline deadline);
    void close_link_locked();
    void finish_failed_child_locked(Deadline deadline);
    static void reap_child(pid_t& pid, int options) noexcept;
    static void finish_child(pid_t& pid, Deadline deadline) noexcept;

    mutable std::timed_mutex mutex_;
    std::atomic<bool> alive_{false};
    pid_t child_pid_ = -1;
    int command_fd_ = -1;
    int ack_fd_ = -1;
    std::uint64_t sequence_ = 0;
    std::optional<net::LineReader> ack_reader_;
    pid_t failed_child_pid_ = -1;  // Належить фоновому потоку до join().
    std::thread failed_child_;
};
