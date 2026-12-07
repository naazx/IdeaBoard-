#include <cstdio>
#include <string>
#include <vector>

#include "client/command.hpp"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                \
        }                                                              \
    } while (0)

using namespace client;
using V = std::vector<std::string>;

static void test_words() {
    CHECK(trim("  a b \r") == "a b");
    CHECK(trim("") == "");
    CHECK(words("  START  20000\t20000 ") == (V{"START", "20000", "20000"}));
    CHECK(words("").empty());
}

static void test_to_request() {
    Cmd c;
    CHECK(to_request("START 20000 20000", c));
    CHECK(c.op == "START" && c.args == (V{"20000", "20000"}));

    CHECK(to_request("ADD I1 Зробити  темну тему\r", c));
    CHECK(c.op == "ADD" && c.args == (V{"I1", "Зробити  темну тему"}));

    CHECK(to_request("ADD I1", c));
    CHECK(c.args == (V{"I1"}));

    CHECK(to_request("ADD", c));
    CHECK(c.args.empty());

    CHECK(to_request("  LIST  ", c));
    CHECK(c.op == "LIST" && c.args.empty());

    CHECK(to_request("FOO bar", c));
    CHECK(c.op == "FOO" && c.args == (V{"bar"}));

    CHECK(to_request("vote I3", c));
    CHECK(c.op == "vote");

    CHECK(!to_request("", c));
    CHECK(!to_request("   ", c));
    CHECK(!to_request("# comment", c));
    CHECK(!to_request("@wait PHASE IDEAS", c));
}

static void test_parse_wait() {
    Wait w;
    CHECK(parse_wait("@wait PHASE VOTING 70000", w));
    CHECK(w.type == "PHASE" && w.arg == "VOTING" && w.timeout_ms == 70000);

    CHECK(parse_wait("@wait PHASE IDEAS", w));
    CHECK(w.type == "PHASE" && w.arg == "IDEAS" && w.timeout_ms == kDefaultWaitMs);

    CHECK(parse_wait("@wait RESULT_READY", w));
    CHECK(w.type == "RESULT_READY" && w.arg.empty() && w.timeout_ms == kDefaultWaitMs);

    CHECK(parse_wait("@wait RESULT_READY 30000", w));
    CHECK(w.arg.empty() && w.timeout_ms == 30000);

    CHECK(parse_wait("@wait RESULT_READY 4 30000", w));
    CHECK(w.arg == "4" && w.timeout_ms == 30000);

    CHECK(!parse_wait("@wait", w));
    CHECK(!parse_wait("@wait PHASE VOTING abc", w));
    CHECK(!parse_wait("@wait PHASE VOTING 1 2", w));
    CHECK(!parse_wait("@quit_hard", w));
    CHECK(!parse_wait("@waitPHASE", w));
}

static void test_timeouts() {
    CHECK(reply_timeout_ms("PROBE") == 10000);
    CHECK(reply_timeout_ms("ADD") == 5000);
    CHECK(reply_timeout_ms("HELLO") == 5000);
}

static void test_event_log() {
    EventLog log;
    Wait ideas{"PHASE", "IDEAS", 1000};
    Wait voting{"PHASE", "VOTING", 1000};
    Wait ready{"RESULT_READY", "", 1000};
    Wait any_phase{"PHASE", "", 1000};

    CHECK(!log.matches(ideas));
    CHECK(!log.matches(any_phase));

    log.set_phase("IDEAS");
    CHECK(log.matches(ideas));
    CHECK(!log.matches(voting));
    CHECK(!log.matches(any_phase));

    log.add("PHASE", {"VOTING", "20000"});
    CHECK(log.phase() == "VOTING");
    CHECK(log.matches(voting));
    CHECK(log.matches(any_phase));
    CHECK(log.matches(ideas) == false);

    log.add("PHASE", {"CLOSED", "0"});
    CHECK(log.matches(voting));
    CHECK(!log.matches(ready));

    log.add("RESULT_READY", {"4", "7"});
    CHECK(log.matches(ready));
    CHECK(log.matches(Wait{"RESULT_READY", "4", 1000}));
    CHECK(!log.matches(Wait{"RESULT_READY", "5", 1000}));
    CHECK(!log.matches(Wait{"RESULT_FAILED", "", 1000}));
}

int main() {
    test_words();
    test_to_request();
    test_parse_wait();
    test_timeouts();
    test_event_log();
    if (failures > 0) {
        std::fprintf(stderr, "command_selftest: %d FAIL\n", failures);
        return 1;
    }
    std::printf("command_selftest: OK\n");
    return 0;
}
