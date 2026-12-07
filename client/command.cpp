#include "client/command.hpp"

#include <limits>
#include <utility>

namespace client {

namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool all_digits(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

bool to_ms(std::string_view s, int& out) {
    if (!all_digits(s) || s.size() > 9) return false;
    int v = 0;
    for (char c : s) v = v * 10 + (c - '0');
    out = v;
    return true;
}

}  // namespace

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
    return s;
}

std::vector<std::string> words(std::string_view s) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && is_space(s[i])) ++i;
        std::size_t start = i;
        while (i < s.size() && !is_space(s[i])) ++i;
        if (i > start) out.emplace_back(s.substr(start, i - start));
    }
    return out;
}

bool to_request(std::string_view line, Cmd& out) {
    out = Cmd{};
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == '@') return false;

    std::size_t sp = 0;
    while (sp < line.size() && !is_space(line[sp])) ++sp;
    out.op = std::string(line.substr(0, sp));
    std::string_view rest = trim(line.substr(sp));

    if (out.op == "ADD") {
        std::size_t id_end = 0;
        while (id_end < rest.size() && !is_space(rest[id_end])) ++id_end;
        if (id_end > 0) out.args.emplace_back(rest.substr(0, id_end));
        std::string_view text = trim(rest.substr(id_end));
        if (!text.empty()) out.args.emplace_back(text);
        return true;
    }
    out.args = words(rest);
    return true;
}

bool parse_wait(std::string_view line, Wait& out) {
    out = Wait{};
    std::vector<std::string> w = words(line);
    if (w.empty() || w[0] != "@wait") return false;
    if (w.size() < 2 || w.size() > 4) return false;
    out.type = w[1];
    if (w.size() == 4) {
        out.arg = w[2];
        return to_ms(w[3], out.timeout_ms);
    }
    if (w.size() == 3) {
        if (out.type != "PHASE" && to_ms(w[2], out.timeout_ms)) return true;
        out.arg = w[2];
    }
    return true;
}

int reply_timeout_ms(std::string_view op) { return op == "PROBE" ? kProbeTimeoutMs : kReplyTimeoutMs; }

void EventLog::set_phase(std::string phase) { phase_ = std::move(phase); }

void EventLog::add(const std::string& type, const std::vector<std::string>& data) {
    seen_.push_back({type, data.empty() ? std::string() : data[0]});
    if (type == "PHASE" && !data.empty()) phase_ = data[0];
}

bool EventLog::matches(const Wait& w) const {
    if (w.type == "PHASE" && !w.arg.empty() && phase_ == w.arg) return true;
    for (const auto& s : seen_) {
        if (s.type == w.type && (w.arg.empty() || s.first == w.arg)) return true;
    }
    return false;
}

}  // namespace client
