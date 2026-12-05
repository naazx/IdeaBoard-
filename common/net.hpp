// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Ілля. Реалізація — у common/net.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace net {
enum class ReadStatus { Line, Eof, Error, TooLong, Timeout };

class LineReader {                      // працює і з сокетом, і з pipe (через read)
public:
    LineReader(int fd, std::size_t max_line);
    ReadStatus next(std::string& out, int timeout_ms = -1);   // out без '\n' і без кінцевого '\r'

private:
    int fd_;
    std::size_t max_line_;
    std::string buf_;                   // накопичені байти, ще не віддані як рядок
};

bool send_all(int sock, std::string_view data);    // send(..., MSG_NOSIGNAL), повтор при EINTR і частковому записі
bool write_all(int fd, std::string_view data);     // write() для pipe, повтор при EINTR і частковому записі
}  // namespace net
