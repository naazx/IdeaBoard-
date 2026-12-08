// Власник: Назар. Протокол — README §5, синхронізація — §7, звернення до tally — §6.3.
#include "server/connection.hpp"

#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "common/journal.hpp"
#include "common/net.hpp"
#include "common/protocol.hpp"
#include "server/helper_link.hpp"
#include "server/phase_timer.hpp"

// ---------------- Connection ----------------

Connection::~Connection() {
    if (fd_ >= 0) close(fd_);
}

bool Connection::send_line(std::string_view line) {
    std::lock_guard<std::mutex> lk(write_mtx_);   // один писач на сокет у кожен момент
    if (broken_) return false;
    if (!net::send_all(fd_, line)) {
        // Клієнт закрився або не читає (спрацював SO_SNDTIMEO). Від'єднуємо його:
        // shutdown розбудить потік читання, той прибере з'єднання з реєстру.
        broken_ = true;
        shutdown(fd_, SHUT_RDWR);
        return false;
    }
    return true;
}

void Connection::shutdown_both() { shutdown(fd_, SHUT_RDWR); }

// ---------------- Registry ----------------

bool Registry::add(const std::shared_ptr<Connection>& c) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (conns_.size() >= kMaxConnections) return false;
    conns_.push_back(c);
    return true;
}

void Registry::remove(const std::shared_ptr<Connection>& c) {
    std::lock_guard<std::mutex> lk(mtx_);
    conns_.erase(std::remove(conns_.begin(), conns_.end(), c), conns_.end());
    c->client_id.clear();   // ID знову вільний (README §7: розрив клієнта)
}

bool Registry::bind_id(const std::shared_ptr<Connection>& c, const std::string& id) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (const auto& other : conns_) {
        if (other != c && other->client_id == id) return false;
    }
    c->client_id = id;
    return true;
}

void Registry::broadcast(std::string_view line) {
    // Копіюємо список під mutex, а надсилаємо вже без нього: повільний клієнт не блокує реєстр.
    std::vector<std::shared_ptr<Connection>> targets;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& c : conns_) {
            if (!c->client_id.empty()) targets.push_back(c);
        }
    }
    for (const auto& c : targets) {
        if (!c->send_line(line)) journal::log(c->client_id, "EVT", "SEND", "ERR:SLOW_OR_CLOSED");
    }
}

void Registry::shutdown_all() {
    std::lock_guard<std::mutex> lk(mtx_);
    for (const auto& c : conns_) c->shutdown_both();
}

std::size_t Registry::size() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return conns_.size();
}

// ---------------- Допоміжне ----------------

namespace {

proto::Err to_proto(board::Error e) {
    switch (e) {
        case board::Error::NOT_FOUND: return proto::Err::NOT_FOUND;
        case board::Error::CONFLICT: return proto::Err::CONFLICT;
        case board::Error::BAD_STATE: return proto::Err::BAD_STATE;
        case board::Error::DUPLICATE: return proto::Err::DUPLICATE;
        case board::Error::HELPER_ERROR: return proto::Err::HELPER_ERROR;
        case board::Error::BUSY: return proto::Err::BUSY;
        case board::Error::BAD_REQUEST:
        case board::Error::NONE: break;
    }
    return proto::Err::BAD_REQUEST;
}

// A, B, C або L1…L10 (README §5.2).
bool valid_client_id(const std::string& id) {
    if (id == "A" || id == "B" || id == "C") return true;
    for (int i = 1; i <= 10; ++i) {
        if (id == "L" + std::to_string(i)) return true;
    }
    return false;
}

// token: 1…32 символи [A-Za-z0-9_-] (README §5.3).
bool valid_token(const std::string& t) {
    if (t.empty() || t.size() > 32) return false;
    for (char c : t) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool known_op(const std::string& op) {
    static const char* const ops[] = {"HELLO", "PROBE", "QUIT", "START", "ADD", "VOTE", "LIST", "RESULTS"};
    return std::any_of(std::begin(ops), std::end(ops), [&](const char* o) { return op == o; });
}

// Результат обробки одного запиту.
struct Outcome {
    std::string line;            // RES (з LF)
    std::string journal_result;  // OK або ERR:<CODE>
    bool close_after = false;    // QUIT
};

Outcome ok(std::uint64_t id, const std::vector<std::string>& data) {
    return {proto::make_ok(id, data), "OK", false};
}

Outcome err(std::uint64_t id, proto::Err e) {
    return {proto::make_err(id, e), std::string("ERR:") + proto::to_string(e), false};
}

Outcome from_board(std::uint64_t id, const board::Reply& r) {
    return r.ok() ? ok(id, r.data) : err(id, to_proto(r.err));
}

// Стан одного з'єднання, який бачить лише його власний потік.
struct Session {
    std::uint64_t last_id = 0;   // request_id має строго зростати
    bool hello_done = false;
};

Outcome handle_request(ServerContext& ctx, const std::shared_ptr<Connection>& conn, Session& s,
                       const proto::Request& req, std::vector<board::Transition>& fired, bool& kick_timer) {
    const std::uint64_t id = req.id;
    if (id <= s.last_id) return err(id, proto::Err::BAD_REQUEST);
    s.last_id = id;

    if (!known_op(req.op)) return err(id, proto::Err::UNKNOWN_OP);
    const auto now = board::Clock::now();

    // ---- до HELLO дозволено лише HELLO ----
    if (!s.hello_done) {
        if (req.op != "HELLO") return err(id, proto::Err::BAD_STATE);
        if (!req.args.empty() || !valid_client_id(req.client)) return err(id, proto::Err::BAD_REQUEST);
        if (!ctx.registry.bind_id(conn, req.client)) return err(id, proto::Err::DUPLICATE);
        s.hello_done = true;
        board::Phase ph = ctx.board.phase(now, fired);
        return ok(id, {"HELLO", req.client, std::to_string(getpid()), board::phase_name(ph)});
    }

    // ---- після HELLO ----
    if (req.client != conn->client_id) return err(id, proto::Err::BAD_REQUEST);
    if (req.op == "HELLO") return err(id, proto::Err::BAD_STATE);

    if (req.op == "START") {
        board::Reply r = ctx.board.start(req.args, now, fired);
        if (r.ok()) kick_timer = true;   // з'явився дедлайн — таймер має його побачити
        return from_board(id, r);
    }
    if (req.op == "ADD") return from_board(id, ctx.board.add(conn->client_id, req.args, now, fired));
    if (req.op == "VOTE") return from_board(id, ctx.board.vote(conn->client_id, req.args, now, fired));
    if (req.op == "LIST") return from_board(id, ctx.board.list(req.args, now, fired));
    if (req.op == "RESULTS") return from_board(id, ctx.board.results(req.args, now, fired));

    // PROBE і QUIT не змінюють дошку, але дедлайн однаково перевіряємо (README §7).
    for (const board::Transition& t : ctx.board.advance_if_expired(now)) fired.push_back(t);

    if (req.op == "QUIT") {
        if (!req.args.empty()) return err(id, proto::Err::BAD_REQUEST);
        Outcome o = ok(id, {"BYE"});
        o.close_after = true;
        return o;
    }

    // PROBE token: сервер → tally (pipe) → сервер → клієнт.
    if (req.args.size() != 1 || !valid_token(req.args[0])) return err(id, proto::Err::BAD_REQUEST);
    if (!ctx.helper.alive()) return err(id, proto::Err::HELPER_ERROR);
    HelperLink::Reply hr = ctx.helper.call("PROBE", {req.args[0]}, kProbeTimeoutMs);
    if (!hr.ok || hr.data.empty() || hr.data[0] != req.args[0]) return err(id, proto::Err::HELPER_ERROR);
    Outcome o = ok(id, {"PROBE", req.args[0]});
    // Токен у журналі: T1 звіряє його з журналом tally (README §12).
    o.journal_result = "OK:" + req.args[0];
    return o;
}

}  // namespace

// ---------------- Цикл з'єднання ----------------

void serve_connection(ServerContext& ctx, const std::shared_ptr<Connection>& conn) {
    net::LineReader reader(conn->fd(), proto::kMaxRequest);
    Session s;
    std::string line;
    std::string why = "DISCONNECT";

    for (;;) {
        net::ReadStatus st = reader.next(line);   // блокуюче читання до LF
        if (st == net::ReadStatus::TooLong) {
            // Понад 512 байт без LF: відповідаємо і закриваємо з'єднання (README §5.1).
            conn->send_line(proto::make_err(0, proto::Err::BAD_REQUEST));
            journal::log(conn->client_id.empty() ? "-" : conn->client_id, "REQ:0", "?", "ERR:BAD_REQUEST");
            why = "DISCONNECT:TOO_LONG";
            break;
        }
        if (st != net::ReadStatus::Line) {
            why = (st == net::ReadStatus::Eof) ? "DISCONNECT:EOF" : "DISCONNECT:ERROR";
            break;
        }

        // bool-версія parse_request зберігає request_id, якщо його вдалося розібрати:
        // тоді помилка йде з ID клієнта, а RES;0 — лише коли ID розібрати неможливо (README §5.2).
        proto::Err perr = proto::Err::BAD_REQUEST;
        proto::Request req;
        if (!proto::parse_request(line, req, perr)) {
            conn->send_line(proto::make_err(req.id, perr));
            journal::log(conn->client_id.empty() ? "-" : conn->client_id, "REQ:" + std::to_string(req.id), "?",
                         std::string("ERR:") + proto::to_string(perr));
            continue;
        }

        std::vector<board::Transition> fired;
        bool kick_timer = false;
        Outcome o = handle_request(ctx, conn, s, req, fired, kick_timer);

        // Спершу відповідь цьому клієнту, потім події всім (mutex дошки вже відпущено).
        bool sent = conn->send_line(o.line);
        journal::log(conn->client_id.empty() ? req.client : conn->client_id, "REQ:" + std::to_string(req.id),
                     req.op, o.journal_result);
        broadcast_transitions(ctx, fired);
        if ((kick_timer || !fired.empty()) && ctx.timer) ctx.timer->notify();

        if (o.close_after) {
            why = "DISCONNECT:QUIT";
            break;
        }
        if (!sent) {
            why = "DISCONNECT:SEND_FAILED";
            break;
        }
    }

    journal::log(conn->client_id.empty() ? "-" : conn->client_id, "-", "TCP", why);
    ctx.registry.remove(conn);   // звільняє client_id; сокет закриє деструктор Connection
}

// ---------------- Події та підрахунок ----------------

void broadcast_transitions(ServerContext& ctx, const std::vector<board::Transition>& fired) {
    for (const board::Transition& t : fired) {
        const char* name = board::phase_name(t.to);
        ctx.registry.broadcast(proto::make_evt("PHASE", {name, std::to_string(t.duration_ms)}));
        journal::log("-", "EVT", "PHASE", name);
    }
}

void run_tally(ServerContext& ctx) {
    board::TallyInput in = ctx.board.tally_input();   // копія; mutex дошки не тримаємо під час I/O
    HelperLink& h = ctx.helper;

    auto call_ok = [&](std::string_view op, const std::vector<std::string>& args) {
        return h.alive() && h.call(op, args, kTallyTimeoutMs).ok;
    };

    bool ok = call_ok("BEGIN", {});
    for (std::size_t i = 0; ok && i < in.ideas.size(); ++i) {
        const board::Idea& idea = in.ideas[i];
        ok = call_ok("IDEA", {idea.id, idea.author, idea.text});
    }
    for (std::size_t i = 0; ok && i < in.votes.size(); ++i) {
        ok = call_ok("VOTE", {in.votes[i].first, in.votes[i].second});
    }

    HelperLink::Reply r;
    if (ok && h.alive()) {
        // ACK;s;OK;<total_votes>;<I3=3,...>;<I3,I4,I1>
        r = h.call("TALLY", {}, kTallyTimeoutMs);
        ok = r.ok && !r.data.empty();
    } else {
        ok = false;
    }

    if (ok) {
        r.data.resize(3);   // порожній рейтинг (0 ідей) — порожні поля
        ctx.board.set_results(r.data[0], r.data[1], r.data[2]);
        ctx.registry.broadcast(
            proto::make_evt("RESULT_READY", {std::to_string(in.ideas.size()), r.data[0]}));
        journal::log("-", "EVT", "RESULT_READY", "OK");
    } else {
        ctx.board.set_results_failed();
        ctx.registry.broadcast(proto::make_evt("RESULT_FAILED", {"HELPER_ERROR"}));
        journal::log("-", "EVT", "RESULT_FAILED", "ERR:HELPER_ERROR");
    }
}
