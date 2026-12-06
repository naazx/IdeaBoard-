// Власник: Назар.
// Board — стан дошки IdeaBoard: фаза, дедлайни, ідеї, голоси, результат підрахунку.
// Тут немає жодного I/O: лише правила з README §5.3 і переходи фаз (§3, §7).
// Усі методи потокобезпечні (внутрішній mutex). Час передається параметром,
// щоб логіку можна було перевіряти детерміновано (див. board_selftest.cpp).
#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace board {

using Clock = std::chrono::steady_clock;   // монотонний годинник
using TimePoint = Clock::time_point;

enum class Phase { IDLE, IDEAS, VOTING, CLOSED };
const char* phase_name(Phase p);

// Ті самі назви, що й коди ERR у протоколі (README §5.5). NONE — успіх.
enum class Error { NONE, BAD_REQUEST, NOT_FOUND, CONFLICT, BAD_STATE, DUPLICATE, HELPER_ERROR, BUSY };
const char* error_name(Error e);

// Відповідь на операцію: або помилка, або поля після "OK" у RES.
struct Reply {
    Error err = Error::NONE;
    std::vector<std::string> data;
    bool ok() const { return err == Error::NONE; }
};

// Перехід фази, який виконав конкретний виклик. З нього формується EVT;PHASE;<to>;<duration_ms>.
struct Transition {
    Phase to;
    int duration_ms;   // для CLOSED — 0
};

struct Idea {
    std::string id, author, text;
};

// Копія даних для TallyService (README §6.3).
struct TallyInput {
    std::vector<Idea> ideas;                                   // у порядку додавання
    std::vector<std::pair<std::string, std::string>> votes;    // (client_id, idea_id) у порядку надходження
};

// Ліміти з README §5.3.
constexpr int kMinPhaseMs = 5000;
constexpr int kMaxPhaseMs = 60000;
constexpr std::size_t kMaxIdeas = 20;
constexpr std::size_t kMaxVotesPerClient = 3;
constexpr std::size_t kMaxIdeaIdLen = 16;
constexpr std::size_t kMaxTextChars = 80;

class Board {
public:
    // Кожна операція спершу перевіряє дедлайн (advance) під тим самим mutex, що й сама операція.
    // Переходи, які виконав саме цей виклик, дописуються у `fired`: викликач розсилає EVT після повернення.

    Reply start(const std::vector<std::string>& args, TimePoint now, std::vector<Transition>& fired);
    Reply add(const std::string& client, const std::vector<std::string>& args, TimePoint now,
              std::vector<Transition>& fired);
    Reply vote(const std::string& client, const std::vector<std::string>& args, TimePoint now,
               std::vector<Transition>& fired);
    Reply list(const std::vector<std::string>& args, TimePoint now, std::vector<Transition>& fired);
    Reply results(const std::vector<std::string>& args, TimePoint now, std::vector<Transition>& fired);

    // Поточна фаза (для відповіді на HELLO). Теж перевіряє дедлайн.
    Phase phase(TimePoint now, std::vector<Transition>& fired);

    // Для потоку таймера.
    std::vector<Transition> advance_if_expired(TimePoint now);
    std::optional<TimePoint> next_deadline() const;   // найближчий дедлайн або nullopt (IDLE/CLOSED)

    // Підрахунок у TallyService. Після переходу в CLOSED рівно один виклик claim_tally() поверне true —
    // той потік (таймер) і запускає підрахунок, потім викликає set_results або set_results_failed.
    bool claim_tally();
    TallyInput tally_input() const;
    void set_results(std::string total_votes, std::string ranking, std::string top3);
    void set_results_failed();

private:
    enum class TallyState { NONE, PENDING, RUNNING, READY, FAILED };

    void advance_locked(TimePoint now, std::vector<Transition>& fired);

    mutable std::mutex mtx_;
    Phase phase_ = Phase::IDLE;
    int vote_ms_ = 0;   // тривалість VOTING для EVT;PHASE;VOTING;<vote_ms>
    TimePoint ideas_deadline_{};
    TimePoint vote_deadline_{};

    std::vector<Idea> ideas_;
    std::map<std::string, std::set<std::string>> votes_by_client_;   // client_id -> ідеї, за які голосував
    std::vector<std::pair<std::string, std::string>> votes_;          // хронологічно

    TallyState tally_ = TallyState::NONE;
    std::string res_total_, res_ranking_, res_top3_;
};

}  // namespace board
