// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Ростик. Реалізація — у common/journal.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <string>
#include <string_view>

namespace journal {
void init(const std::string& path, const std::string& role);   // відкриває CSV, пише заголовок
void log(std::string_view client_id, std::string_view ref,
         std::string_view op, std::string_view result);         // потокобезпечно, flush після кожного запису
}  // namespace journal
