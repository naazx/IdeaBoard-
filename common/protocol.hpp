// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Ілля. Реалізація — у common/protocol.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace proto {
constexpr std::size_t kMaxRequest  = 512;
constexpr std::size_t kMaxResponse = 4096;

enum class Err { BAD_REQUEST, UNKNOWN_OP, NOT_FOUND, CONFLICT, BAD_STATE, DUPLICATE, HELPER_ERROR, BUSY };
const char* to_string(Err e);

struct Request {
    std::uint64_t id = 0;
    std::string client;                 // client_id
    std::string op;                     // HELLO, PROBE, ...
    std::vector<std::string> args;
};

std::vector<std::string> split(std::string_view line, char sep);   // без LF
bool is_valid_field(std::string_view s);                           // немає ';', '\r', '\n'
// Розбирає рядок REQ (без LF). Перевіряє лише формат; правила операцій перевіряє Board.
std::optional<Request> parse_request(std::string_view line, Err& err);

std::string make_ok (std::uint64_t id, const std::vector<std::string>& data);  // повертає рядок з LF
std::string make_err(std::uint64_t id, Err e);
std::string make_evt(std::string_view type, const std::vector<std::string>& data);
std::string make_req(std::uint64_t id, std::string_view client, std::string_view op,
                     const std::vector<std::string>& args);

bool parse_request(std::string_view line, Request& out, Err& err);

struct Response {
    std::uint64_t id = 0;
    bool ok = false;
    std::string err;
    std::vector<std::string> data;
};

struct Event {
    std::string type;
    std::vector<std::string> data;
};

bool parse_response(std::string_view line, Response& out, std::string_view kind = "RES");
bool parse_event(std::string_view line, Event& out);
std::string make_line(const std::vector<std::string>& fields);
}  // namespace proto
