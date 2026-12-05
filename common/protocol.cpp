#include "common/protocol.hpp"

#include <iterator>
#include <limits>
#include <utility>

namespace proto {

namespace {

bool parse_id(std::string_view s, bool allow_zero, std::uint64_t& out) {
    if (s.empty()) return false;
    if (s.size() > 1 && s[0] == '0') return false;
    std::uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (v > (std::numeric_limits<std::uint64_t>::max() - d) / 10) return false;
        v = v * 10 + d;
    }
    if (v == 0 && !allow_zero) return false;
    out = v;
    return true;
}

bool all_fields_valid(const std::vector<std::string>& fields) {
    for (const auto& f : fields) {
        if (!is_valid_field(f)) return false;
    }
    return true;
}

}  // namespace

const char* to_string(Err e) {
    switch (e) {
        case Err::BAD_REQUEST: return "BAD_REQUEST";
        case Err::UNKNOWN_OP: return "UNKNOWN_OP";
        case Err::NOT_FOUND: return "NOT_FOUND";
        case Err::CONFLICT: return "CONFLICT";
        case Err::BAD_STATE: return "BAD_STATE";
        case Err::DUPLICATE: return "DUPLICATE";
        case Err::HELPER_ERROR: return "HELPER_ERROR";
        case Err::BUSY: return "BUSY";
    }
    return "BAD_REQUEST";
}

std::vector<std::string> split(std::string_view line, char sep) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (true) {
        std::size_t pos = line.find(sep, start);
        if (pos == std::string_view::npos) {
            out.emplace_back(line.substr(start));
            return out;
        }
        out.emplace_back(line.substr(start, pos - start));
        start = pos + 1;
    }
}

bool is_valid_field(std::string_view s) {
    return s.find_first_of(";\r\n") == std::string_view::npos;
}

bool parse_request(std::string_view line, Request& out, Err& err) {
    out = Request{};
    err = Err::BAD_REQUEST;
    if (line.size() >= kMaxRequest) return false;

    std::vector<std::string> f = split(line, ';');
    if (f[0] != "REQ" || f.size() < 2) return false;
    if (!parse_id(f[1], false, out.id)) return false;
    if (f.size() < 4 || f[2].empty() || f[3].empty()) return false;
    if (!all_fields_valid(f)) return false;

    out.client = std::move(f[2]);
    out.op = std::move(f[3]);
    out.args.assign(std::make_move_iterator(f.begin() + 4), std::make_move_iterator(f.end()));
    return true;
}

std::optional<Request> parse_request(std::string_view line, Err& err) {
    Request r;
    if (!parse_request(line, r, err)) return std::nullopt;
    return r;
}

bool parse_response(std::string_view line, Response& out, std::string_view kind) {
    out = Response{};
    std::vector<std::string> f = split(line, ';');
    if (f.size() < 3 || f[0] != kind) return false;
    if (!parse_id(f[1], true, out.id)) return false;
    if (!all_fields_valid(f)) return false;

    if (f[2] == "OK") {
        out.ok = true;
        out.data.assign(std::make_move_iterator(f.begin() + 3), std::make_move_iterator(f.end()));
        return true;
    }
    if (f[2] == "ERR" && f.size() == 4 && !f[3].empty()) {
        out.err = std::move(f[3]);
        return true;
    }
    return false;
}

bool parse_event(std::string_view line, Event& out) {
    out = Event{};
    std::vector<std::string> f = split(line, ';');
    if (f.size() < 2 || f[0] != "EVT" || f[1].empty()) return false;
    if (!all_fields_valid(f)) return false;

    out.type = std::move(f[1]);
    out.data.assign(std::make_move_iterator(f.begin() + 2), std::make_move_iterator(f.end()));
    return true;
}

std::string make_line(const std::vector<std::string>& fields) {
    std::string s;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) s += ';';
        s += fields[i];
    }
    s += '\n';
    return s;
}

std::string make_ok(std::uint64_t id, const std::vector<std::string>& data) {
    std::vector<std::string> f{"RES", std::to_string(id), "OK"};
    f.insert(f.end(), data.begin(), data.end());
    return make_line(f);
}

std::string make_err(std::uint64_t id, Err e) {
    return make_line({"RES", std::to_string(id), "ERR", to_string(e)});
}

std::string make_evt(std::string_view type, const std::vector<std::string>& data) {
    std::vector<std::string> f{"EVT", std::string(type)};
    f.insert(f.end(), data.begin(), data.end());
    return make_line(f);
}

std::string make_req(std::uint64_t id, std::string_view client, std::string_view op,
                     const std::vector<std::string>& args) {
    std::vector<std::string> f{"REQ", std::to_string(id), std::string(client), std::string(op)};
    f.insert(f.end(), args.begin(), args.end());
    return make_line(f);
}

}  // namespace proto
