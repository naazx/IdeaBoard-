// Власник: Назар. Правила — README §5.3, переходи фаз — §3 і §7.
#include "server/board.hpp"

#include <algorithm>

namespace board {

namespace {

// Ціле число з самих цифр у межах [lo, hi]. Без знаків, пробілів і переповнення.
bool parse_int(const std::string& s, int lo, int hi, int& out) {
    if (s.empty() || s.size() > 9) return false;
    long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    if (v < lo || v > hi) return false;
    out = static_cast<int>(v);
    return true;
}

// idea_id: 1…16 символів [A-Za-z0-9_].
bool valid_idea_id(const std::string& s) {
    if (s.empty() || s.size() > kMaxIdeaIdLen) return false;
    for (char c : s) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

// Перевіряє, що s — коректний UTF-8, і рахує символи. false — зламана послідовність
// (зайвий байт продовження, обрізаний символ, overlong-кодування, сурогати, > U+10FFFF).
// Без цієї перевірки 'a' + 400 байтів 0x80 рахувались би як 1 символ і обходили ліміт 80.
bool utf8_length(const std::string& s, std::size_t& chars) {
    chars = 0;
    std::size_t i = 0;
    const std::size_t n = s.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len = 0;
        unsigned char lo = 0x80, hi = 0xBF;   // допустимі межі ДРУГОГО байта
        if (c <= 0x7F) {
            len = 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            len = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            if (c == 0xE0) lo = 0xA0;   // overlong
            if (c == 0xED) hi = 0x9F;   // сурогати U+D800…U+DFFF
        } else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            if (c == 0xF0) lo = 0x90;   // overlong
            if (c == 0xF4) hi = 0x8F;   // > U+10FFFF
        } else {
            return false;   // 0x80…0xC1 або 0xF5…0xFF не можуть починати символ
        }
        if (i + len > n) return false;   // обрізаний символ
        for (std::size_t k = 1; k < len; ++k) {
            unsigned char b = static_cast<unsigned char>(s[i + k]);
            unsigned char min = (k == 1) ? lo : 0x80;
            unsigned char max = (k == 1) ? hi : 0xBF;
            if (b < min || b > max) return false;
        }
        i += len;
        ++chars;
    }
    return true;
}

// text: 1…80 символів коректного UTF-8, без ';', '|', '\r', '\n'.
bool valid_text(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c == ';' || c == '|' || c == '\r' || c == '\n') return false;
    }
    std::size_t chars = 0;
    return utf8_length(s, chars) && chars <= kMaxTextChars;
}

Reply fail(Error e) { return Reply{e, {}}; }

}  // namespace

const char* phase_name(Phase p) {
    switch (p) {
        case Phase::IDLE: return "IDLE";
        case Phase::IDEAS: return "IDEAS";
        case Phase::VOTING: return "VOTING";
        case Phase::CLOSED: return "CLOSED";
    }
    return "?";
}

const char* error_name(Error e) {
    switch (e) {
        case Error::NONE: return "NONE";
        case Error::BAD_REQUEST: return "BAD_REQUEST";
        case Error::NOT_FOUND: return "NOT_FOUND";
        case Error::CONFLICT: return "CONFLICT";
        case Error::BAD_STATE: return "BAD_STATE";
        case Error::DUPLICATE: return "DUPLICATE";
        case Error::HELPER_ERROR: return "HELPER_ERROR";
        case Error::BUSY: return "BUSY";
    }
    return "?";
}

// Викликати лише під mtx_. Може виконати два переходи поспіль, якщо обидва дедлайни вже минули.
void Board::advance_locked(TimePoint now, std::vector<Transition>& fired) {
    if (phase_ == Phase::IDEAS && now >= ideas_deadline_) {
        phase_ = Phase::VOTING;
        fired.push_back({Phase::VOTING, vote_ms_});
    }
    if (phase_ == Phase::VOTING && now >= vote_deadline_) {
        phase_ = Phase::CLOSED;
        tally_ = TallyState::PENDING;   // далі підрахунок забирає таймер через claim_tally()
        fired.push_back({Phase::CLOSED, 0});
    }
}

std::vector<Transition> Board::advance_if_expired(TimePoint now) {
    std::vector<Transition> fired;
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    return fired;
}

std::optional<TimePoint> Board::next_deadline() const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (phase_ == Phase::IDEAS) return ideas_deadline_;
    if (phase_ == Phase::VOTING) return vote_deadline_;
    return std::nullopt;
}

Phase Board::phase(TimePoint now, std::vector<Transition>& fired) {
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    return phase_;
}

// START ideas_ms vote_ms — лише з IDLE, кожна тривалість 5000…60000 мс.
Reply Board::start(const std::vector<std::string>& args, TimePoint now, std::vector<Transition>& fired) {
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    if (args.size() != 2) return fail(Error::BAD_REQUEST);
    int ideas_ms = 0, vote_ms = 0;
    if (!parse_int(args[0], kMinPhaseMs, kMaxPhaseMs, ideas_ms) ||
        !parse_int(args[1], kMinPhaseMs, kMaxPhaseMs, vote_ms)) {
        return fail(Error::BAD_REQUEST);
    }
    if (phase_ != Phase::IDLE) return fail(Error::BAD_STATE);

    phase_ = Phase::IDEAS;
    vote_ms_ = vote_ms;
    // Дедлайни рахуються від одного моменту START, тому похибка не накопичується.
    ideas_deadline_ = now + std::chrono::milliseconds(ideas_ms);
    vote_deadline_ = ideas_deadline_ + std::chrono::milliseconds(vote_ms);
    fired.push_back({Phase::IDEAS, ideas_ms});
    // Числа, а не сирі аргументи: на "START 05000 …" відповідь STARTED;5000, як і в EVT;PHASE;IDEAS;5000.
    return Reply{Error::NONE, {"STARTED", std::to_string(ideas_ms), std::to_string(vote_ms)}};
}

// ADD idea_id text — лише в IDEAS.
Reply Board::add(const std::string& client, const std::vector<std::string>& args, TimePoint now,
                 std::vector<Transition>& fired) {
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    if (args.size() != 2 || !valid_idea_id(args[0]) || !valid_text(args[1])) return fail(Error::BAD_REQUEST);
    if (phase_ != Phase::IDEAS) return fail(Error::BAD_STATE);
    for (const Idea& i : ideas_) {
        if (i.id == args[0]) return fail(Error::DUPLICATE);
    }
    if (ideas_.size() >= kMaxIdeas) return fail(Error::BUSY);

    ideas_.push_back({args[0], client, args[1]});
    return Reply{Error::NONE, {"ADDED", args[0]}};
}

// VOTE idea_id — лише у VOTING, до 3 голосів за різні ідеї.
Reply Board::vote(const std::string& client, const std::vector<std::string>& args, TimePoint now,
                  std::vector<Transition>& fired) {
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    if (args.size() != 1 || !valid_idea_id(args[0])) return fail(Error::BAD_REQUEST);
    if (phase_ != Phase::VOTING) return fail(Error::BAD_STATE);
    const std::string& id = args[0];
    bool exists = std::any_of(ideas_.begin(), ideas_.end(), [&](const Idea& i) { return i.id == id; });
    if (!exists) return fail(Error::NOT_FOUND);

    std::set<std::string>& mine = votes_by_client_[client];
    if (mine.count(id) != 0) return fail(Error::DUPLICATE);
    if (mine.size() >= kMaxVotesPerClient) return fail(Error::CONFLICT);

    mine.insert(id);
    votes_.emplace_back(client, id);
    std::size_t left = kMaxVotesPerClient - mine.size();
    return Reply{Error::NONE, {"VOTED", id, std::to_string(left)}};
}

// LIST — будь-коли. Голоси не показуємо.
Reply Board::list(const std::vector<std::string>& args, TimePoint now, std::vector<Transition>& fired) {
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    if (!args.empty()) return fail(Error::BAD_REQUEST);
    Reply r{Error::NONE, {"LIST", phase_name(phase_), std::to_string(ideas_.size())}};
    for (const Idea& i : ideas_) r.data.push_back(i.id + "|" + i.author + "|" + i.text);
    return r;
}

// RESULTS — лише в CLOSED, коли tally вже порахував.
Reply Board::results(const std::vector<std::string>& args, TimePoint now, std::vector<Transition>& fired) {
    std::lock_guard<std::mutex> lk(mtx_);
    advance_locked(now, fired);
    if (!args.empty()) return fail(Error::BAD_REQUEST);
    if (phase_ != Phase::CLOSED) return fail(Error::BAD_STATE);
    switch (tally_) {
        case TallyState::READY:
            return Reply{Error::NONE, {"RESULTS", res_total_, res_ranking_, "TOP3=" + res_top3_}};
        case TallyState::FAILED:
            return fail(Error::HELPER_ERROR);
        default:
            return fail(Error::BUSY);   // PENDING або RUNNING
    }
}

bool Board::claim_tally() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (tally_ != TallyState::PENDING) return false;
    tally_ = TallyState::RUNNING;
    return true;
}

TallyInput Board::tally_input() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return TallyInput{ideas_, votes_};
}

void Board::set_results(std::string total_votes, std::string ranking, std::string top3) {
    std::lock_guard<std::mutex> lk(mtx_);
    res_total_ = std::move(total_votes);
    res_ranking_ = std::move(ranking);
    res_top3_ = std::move(top3);
    tally_ = TallyState::READY;
}

void Board::set_results_failed() {
    std::lock_guard<std::mutex> lk(mtx_);
    tally_ = TallyState::FAILED;
}

}  // namespace board
