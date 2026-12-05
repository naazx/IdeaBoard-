// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Арсен. Реалізація — у server/helper_link.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <sys/types.h>

#include <mutex>
#include <string>
#include <string_view>
#include <vector>

class HelperLink {
public:
    struct Reply {
        bool ok = false;
        std::vector<std::string> data;   // поля після OK
        std::string err;                 // код помилки tally або "HELPER_ERROR"
    };
    bool  start(const std::string& tally_path, const std::vector<std::string>& args); // pipe2+fork+exec+PING
    Reply call(std::string_view op, const std::vector<std::string>& args, int timeout_ms);
    bool  alive() const;
    pid_t pid() const;
    void  stop();                        // END, закрити кінці, waitpid; можна викликати повторно

    // Приватні поля — на розсуд Арсена (дескриптори, pid, seq, mutex, LineReader).
};
