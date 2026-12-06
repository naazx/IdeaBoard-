#include <cstdio>
#include <string>
#include <vector>

#include "common/protocol.hpp"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                \
        }                                                              \
    } while (0)

using namespace proto;
using V = std::vector<std::string>;

static void test_split() {
    CHECK(split("REQ;1;A;HELLO", ';') == (V{"REQ", "1", "A", "HELLO"}));
    CHECK(split("a;;b;", ';') == (V{"a", "", "b", ""}));
    CHECK(split("", ';') == (V{""}));
    CHECK(split(";", ';') == (V{"", ""}));
}

static void test_valid_field() {
    CHECK(is_valid_field("Зробити темну тему"));
    CHECK(is_valid_field(""));
    CHECK(!is_valid_field("a;b"));
    CHECK(!is_valid_field("a\rb"));
    CHECK(!is_valid_field("a\nb"));
}

static void test_parse_request_ok() {
    Request r;
    Err e = Err::BUSY;
    CHECK(parse_request("REQ;3;A;ADD;I1;Зробити темну тему", r, e));
    CHECK(r.id == 3);
    CHECK(r.client == "A");
    CHECK(r.op == "ADD");
    CHECK(r.args == (V{"I1", "Зробити темну тему"}));

    CHECK(parse_request("REQ;1;B;HELLO", r, e));
    CHECK(r.id == 1 && r.client == "B" && r.op == "HELLO" && r.args.empty());

    CHECK(parse_request("REQ;5;A;ADD;I1;", r, e));
    CHECK(r.args == (V{"I1", ""}));

    CHECK(parse_request("REQ;18446744073709551615;A;LIST", r, e));
    CHECK(r.id == 18446744073709551615ULL);

    CHECK(parse_request("REQ;2;A;FOO;bar", r, e));
    CHECK(r.op == "FOO");
}

static void test_parse_request_keeps_id() {
    Request r;
    Err e = Err::BUSY;
    CHECK(!parse_request("REQ;7;A", r, e));
    CHECK(r.id == 7 && e == Err::BAD_REQUEST);

    CHECK(!parse_request("REQ;8;;HELLO", r, e));
    CHECK(r.id == 8);

    CHECK(!parse_request("REQ;9;A;", r, e));
    CHECK(r.id == 9);

    CHECK(!parse_request("REQ;10;A;ADD;I1;a\rb", r, e));
    CHECK(r.id == 10);
}

static void test_parse_request_bad_id() {
    Request r;
    Err e = Err::BUSY;
    const char* bad[] = {"REQ;0;A;HELLO", "REQ;07;A;HELLO", "REQ;-1;A;HELLO", "REQ;+1;A;HELLO",
                         "REQ;1a;A;HELLO", "REQ;;A;HELLO", "REQ;18446744073709551616;A;HELLO",
                         "RES;1;A;HELLO", "req;1;A;HELLO", "REQ", "", "HELLO"};
    for (const char* line : bad) {
        r.id = 123;
        CHECK(!parse_request(line, r, e));
        CHECK(r.id == 0);
        CHECK(e == Err::BAD_REQUEST);
    }
}

static void test_parse_request_length() {
    Request r;
    Err e = Err::BUSY;
    std::string base = "REQ;1;A;ADD;I1;";
    std::string ok = base + std::string(kMaxRequest - 1 - base.size(), 'x');
    CHECK(ok.size() == 511);
    CHECK(parse_request(ok, r, e));
    std::string bad = ok + "x";
    CHECK(!parse_request(bad, r, e));
}

static void test_optional_wrapper() {
    Err e = Err::BUSY;
    auto r = parse_request("REQ;4;C;VOTE;I3", e);
    CHECK(r.has_value());
    CHECK(r && r->id == 4 && r->client == "C" && r->op == "VOTE" && r->args == (V{"I3"}));
    CHECK(!parse_request("REQ;4;C", e).has_value());
    CHECK(e == Err::BAD_REQUEST);
}

static void test_make() {
    CHECK(make_line({"ACK", "1", "OK", "READY", "4125"}) == "ACK;1;OK;READY;4125\n");
    CHECK(make_line({}) == "\n");
    CHECK(make_ok(3, {"ADDED", "I1"}) == "RES;3;OK;ADDED;I1\n");
    CHECK(make_ok(8, {"BYE"}) == "RES;8;OK;BYE\n");
    CHECK(make_err(5, Err::DUPLICATE) == "RES;5;ERR;DUPLICATE\n");
    CHECK(make_err(0, Err::BAD_REQUEST) == "RES;0;ERR;BAD_REQUEST\n");
    CHECK(make_evt("PHASE", {"VOTING", "20000"}) == "EVT;PHASE;VOTING;20000\n");
    CHECK(make_evt("PHASE", {"CLOSED", "0"}) == "EVT;PHASE;CLOSED;0\n");
    CHECK(make_req(4, "A", "VOTE", {"I3"}) == "REQ;4;A;VOTE;I3\n");
    CHECK(make_req(1, "B", "HELLO", {}) == "REQ;1;B;HELLO\n");
}

static void test_to_string() {
    CHECK(std::string(to_string(Err::BAD_REQUEST)) == "BAD_REQUEST");
    CHECK(std::string(to_string(Err::UNKNOWN_OP)) == "UNKNOWN_OP");
    CHECK(std::string(to_string(Err::NOT_FOUND)) == "NOT_FOUND");
    CHECK(std::string(to_string(Err::CONFLICT)) == "CONFLICT");
    CHECK(std::string(to_string(Err::BAD_STATE)) == "BAD_STATE");
    CHECK(std::string(to_string(Err::DUPLICATE)) == "DUPLICATE");
    CHECK(std::string(to_string(Err::HELPER_ERROR)) == "HELPER_ERROR");
    CHECK(std::string(to_string(Err::BUSY)) == "BUSY");
}

static void test_parse_response() {
    Response r;
    CHECK(parse_response("RES;6;OK;RESULTS;7;I3=3,I4=2,I1=1,I2=1;TOP3=I3,I4,I1", r));
    CHECK(r.id == 6 && r.ok && r.err.empty());
    CHECK(r.data == (V{"RESULTS", "7", "I3=3,I4=2,I1=1,I2=1", "TOP3=I3,I4,I1"}));

    CHECK(parse_response("RES;8;OK", r));
    CHECK(r.ok && r.data.empty());

    CHECK(parse_response("RES;5;ERR;DUPLICATE", r));
    CHECK(r.id == 5 && !r.ok && r.err == "DUPLICATE" && r.data.empty());

    CHECK(parse_response("RES;0;ERR;BAD_REQUEST", r));
    CHECK(r.id == 0 && r.err == "BAD_REQUEST");

    CHECK(parse_response("ACK;1;OK;READY;4125", r, "ACK"));
    CHECK(r.id == 1 && r.ok && r.data == (V{"READY", "4125"}));
    CHECK(parse_response("ACK;3;ERR;UNKNOWN_OP", r, "ACK"));
    CHECK(!r.ok && r.err == "UNKNOWN_OP");

    CHECK(!parse_response("ACK;1;OK", r));
    CHECK(!parse_response("RES;1;OK", r, "ACK"));
    CHECK(!parse_response("RES;1", r));
    CHECK(!parse_response("RES;x;OK", r));
    CHECK(!parse_response("RES;01;OK", r));
    CHECK(!parse_response("RES;1;MAYBE", r));
    CHECK(!parse_response("RES;1;ERR", r));
    CHECK(!parse_response("RES;1;ERR;", r));
    CHECK(!parse_response("RES;1;ERR;A;B", r));
    CHECK(!parse_response("EVT;PHASE;IDEAS;20000", r));
}

static void test_parse_event() {
    Event ev;
    CHECK(parse_event("EVT;PHASE;IDEAS;20000", ev));
    CHECK(ev.type == "PHASE" && ev.data == (V{"IDEAS", "20000"}));
    CHECK(parse_event("EVT;RESULT_READY;4;7", ev));
    CHECK(ev.type == "RESULT_READY" && ev.data == (V{"4", "7"}));
    CHECK(parse_event("EVT;X", ev));
    CHECK(ev.type == "X" && ev.data.empty());
    CHECK(!parse_event("EVT", ev));
    CHECK(!parse_event("EVT;", ev));
    CHECK(!parse_event("RES;1;OK;BYE", ev));
}

static void test_round_trip() {
    std::string line = make_req(42, "L10", "PROBE", {"tok_42-x"});
    CHECK(line.back() == '\n');
    line.pop_back();
    Request r;
    Err e = Err::BUSY;
    CHECK(parse_request(line, r, e));
    CHECK(r.id == 42 && r.client == "L10" && r.op == "PROBE" && r.args == (V{"tok_42-x"}));

    std::string res = make_ok(42, {"PROBE", "tok_42-x"});
    res.pop_back();
    Response resp;
    CHECK(parse_response(res, resp));
    CHECK(resp.id == 42 && resp.ok && resp.data == (V{"PROBE", "tok_42-x"}));

    std::string evt = make_evt("RESULT_FAILED", {"HELPER_ERROR"});
    evt.pop_back();
    Event ev;
    CHECK(parse_event(evt, ev));
    CHECK(ev.type == "RESULT_FAILED" && ev.data == (V{"HELPER_ERROR"}));
}

int main() {
    test_split();
    test_valid_field();
    test_parse_request_ok();
    test_parse_request_keeps_id();
    test_parse_request_bad_id();
    test_parse_request_length();
    test_optional_wrapper();
    test_make();
    test_to_string();
    test_parse_response();
    test_parse_event();
    test_round_trip();
    if (failures > 0) {
        std::fprintf(stderr, "protocol_selftest: %d FAIL\n", failures);
        return 1;
    }
    std::printf("protocol_selftest: OK\n");
    return 0;
}
