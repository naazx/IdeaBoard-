#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace client {

constexpr int kDefaultWaitMs = 70000;
constexpr int kProbeTimeoutMs = 10000;
constexpr int kReplyTimeoutMs = 5000;

struct Cmd {
    std::string op;
    std::vector<std::string> args;
};

struct Wait {
    std::string type;
    std::string arg;
    int timeout_ms = kDefaultWaitMs;
};

std::string_view trim(std::string_view s);
std::vector<std::string> words(std::string_view s);

bool to_request(std::string_view line, Cmd& out);
bool parse_wait(std::string_view line, Wait& out);
int reply_timeout_ms(std::string_view op);

class EventLog {
public:
    void set_phase(std::string phase);
    void add(const std::string& type, const std::vector<std::string>& data);
    bool matches(const Wait& w) const;
    const std::string& phase() const { return phase_; }

private:
    struct Seen {
        std::string type;
        std::string first;
    };
    std::vector<Seen> seen_;
    std::string phase_;
};

}  // namespace client
