// Власник: Назар. Самоперевірка Board без мережі: контрольний сценарій (README §12) і граничні випадки.
// Запуск: ./build/board_selftest  (або ctest --test-dir build)
#include <cstdio>
#include <string>
#include <vector>

#include "server/board.hpp"

using namespace board;
using std::chrono::milliseconds;

static int g_failed = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failed;                                                      \
        }                                                                    \
    } while (0)

static std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) s += (i ? ";" : "") + v[i];
    return s;
}

// Операція виконується рівно один раз (результат зберігаємо), бо Board змінює стан.
static void expect_ok(const Reply& r, const std::string& text, int line) {
    if (!r.ok() || join(r.data) != text) {
        std::fprintf(stderr, "FAIL line %d: очікували OK;%s, отримали %s;%s\n", line, text.c_str(),
                     r.ok() ? "OK" : error_name(r.err), join(r.data).c_str());
        ++g_failed;
    }
}
static void expect_err(const Reply& r, Error e, int line) {
    if (r.err != e) {
        std::fprintf(stderr, "FAIL line %d: очікували ERR;%s, отримали %s\n", line, error_name(e),
                     r.ok() ? ("OK;" + join(r.data)).c_str() : error_name(r.err));
        ++g_failed;
    }
}
#define EXPECT_OK(reply, text) expect_ok((reply), (text), __LINE__)
#define EXPECT_ERR(reply, code) expect_err((reply), Error::code, __LINE__)

static const TimePoint T0 = TimePoint{} + std::chrono::hours(1);
static TimePoint at(int ms) { return T0 + milliseconds(ms); }

// Контрольний сценарій варіанта: 20 с + 20 с.
static void control_scenario() {
    Board b;
    std::vector<Transition> f;

    CHECK(b.phase(at(0), f) == Phase::IDLE);
    EXPECT_ERR(b.results({}, at(0), f), BAD_STATE);
    EXPECT_ERR(b.add("A", {"I1", "x"}, at(0), f), BAD_STATE);

    EXPECT_OK(b.start({"20000", "20000"}, at(0), f), "STARTED;20000;20000");
    CHECK(f.size() == 1 && f[0].to == Phase::IDEAS && f[0].duration_ms == 20000);
    CHECK(b.next_deadline() == at(20000));
    EXPECT_ERR(b.start({"20000", "20000"}, at(1), f), BAD_STATE);

    f.clear();
    EXPECT_OK(b.add("A", {"I1", "Темна тема"}, at(1000), f), "ADDED;I1");
    EXPECT_OK(b.add("B", {"I2", "Idea two"}, at(1100), f), "ADDED;I2");
    EXPECT_OK(b.add("B", {"I3", "Idea three"}, at(1200), f), "ADDED;I3");
    EXPECT_OK(b.add("C", {"I4", "Idea four"}, at(1300), f), "ADDED;I4");
    EXPECT_ERR(b.add("C", {"I4", "again"}, at(1400), f), DUPLICATE);
    EXPECT_ERR(b.vote("A", {"I1"}, at(1500), f), BAD_STATE);
    CHECK(f.empty());

    EXPECT_OK(b.list({}, at(1600), f), "LIST;IDEAS;4;I1|A|Темна тема;I2|B|Idea two;I3|B|Idea three;I4|C|Idea four");

    // Таймер ще не прокинувся, але дедлайн уже минув: команда сама виконує перехід.
    EXPECT_ERR(b.add("A", {"I5", "late"}, at(20000), f), BAD_STATE);
    CHECK(f.size() == 1 && f[0].to == Phase::VOTING && f[0].duration_ms == 20000);
    CHECK(b.advance_if_expired(at(20001)).empty());   // перехід не повторюється
    CHECK(b.next_deadline() == at(40000));

    f.clear();
    EXPECT_OK(b.vote("A", {"I1"}, at(21000), f), "VOTED;I1;2");
    EXPECT_OK(b.vote("A", {"I3"}, at(21001), f), "VOTED;I3;1");
    EXPECT_OK(b.vote("B", {"I2"}, at(21002), f), "VOTED;I2;2");
    EXPECT_OK(b.vote("B", {"I3"}, at(21003), f), "VOTED;I3;1");
    EXPECT_OK(b.vote("B", {"I4"}, at(21004), f), "VOTED;I4;0");
    EXPECT_OK(b.vote("C", {"I3"}, at(21005), f), "VOTED;I3;2");
    EXPECT_OK(b.vote("C", {"I4"}, at(21006), f), "VOTED;I4;1");
    EXPECT_ERR(b.vote("C", {"I3"}, at(21007), f), DUPLICATE);
    EXPECT_ERR(b.vote("C", {"I9"}, at(21008), f), NOT_FOUND);
    EXPECT_ERR(b.results({}, at(21009), f), BAD_STATE);
    CHECK(!b.claim_tally());

    // Перехід у CLOSED робить таймер.
    std::vector<Transition> t = b.advance_if_expired(at(40000));
    CHECK(t.size() == 1 && t[0].to == Phase::CLOSED && t[0].duration_ms == 0);
    CHECK(!b.next_deadline().has_value());
    EXPECT_ERR(b.results({}, at(40001), f), BUSY);

    CHECK(b.claim_tally());
    CHECK(!b.claim_tally());   // рівно один раз
    TallyInput in = b.tally_input();
    CHECK(in.ideas.size() == 4 && in.votes.size() == 7);
    CHECK(in.ideas[0].id == "I1" && in.ideas[0].author == "A");
    CHECK(in.votes[0] == std::make_pair(std::string("A"), std::string("I1")));
    EXPECT_ERR(b.results({}, at(40002), f), BUSY);

    b.set_results("7", "I3=3,I4=2,I1=1,I2=1", "I3,I4,I1");
    EXPECT_OK(b.results({}, at(41000), f), "RESULTS;7;I3=3,I4=2,I1=1,I2=1;TOP3=I3,I4,I1");
    EXPECT_ERR(b.vote("A", {"I1"}, at(42000), f), BAD_STATE);
    EXPECT_ERR(b.start({"20000", "20000"}, at(42000), f), BAD_STATE);
    CHECK(f.empty());
}

static void validation() {
    Board b;
    std::vector<Transition> f;
    EXPECT_ERR(b.start({"4999", "20000"}, at(0), f), BAD_REQUEST);
    EXPECT_ERR(b.start({"20000", "60001"}, at(0), f), BAD_REQUEST);
    EXPECT_ERR(b.start({"20000"}, at(0), f), BAD_REQUEST);
    EXPECT_ERR(b.start({"+20000", "20000"}, at(0), f), BAD_REQUEST);
    EXPECT_ERR(b.start({"abc", "20000"}, at(0), f), BAD_REQUEST);
    EXPECT_ERR(b.list({"x"}, at(0), f), BAD_REQUEST);
    CHECK(f.empty());
    // Ведучі нулі приймаються, але у відповіді — нормалізоване число (як і в EVT).
    EXPECT_OK(b.start({"05000", "60000"}, at(0), f), "STARTED;5000;60000");
    CHECK(f.size() == 1 && f[0].duration_ms == 5000);

    std::string cyr80;
    for (int i = 0; i < 80; ++i) cyr80 += "ї";   // 80 символів, 160 байт
    EXPECT_OK(b.add("A", {"I1", cyr80}, at(1), f), "ADDED;I1");
    EXPECT_ERR(b.add("A", {"I2", cyr80 + "ї"}, at(2), f), BAD_REQUEST);
    EXPECT_ERR(b.add("A", {"I2", std::string(81, 'a')}, at(2), f), BAD_REQUEST);
    EXPECT_ERR(b.add("A", {"I2", "a|b"}, at(2), f), BAD_REQUEST);
    // Зламаний UTF-8 → BAD_REQUEST (інакше 400 байтів продовження рахувались би як 0 символів).
    EXPECT_ERR(b.add("A", {"I2", "a" + std::string(400, '\x80')}, at(2), f), BAD_REQUEST);
    EXPECT_ERR(b.add("A", {"I2", std::string("\x80")}, at(2), f), BAD_REQUEST);         // продовження без початку
    EXPECT_ERR(b.add("A", {"I2", std::string("ab\xD0")}, at(2), f), BAD_REQUEST);       // обрізаний символ
    EXPECT_ERR(b.add("A", {"I2", std::string("\xC0\xAF")}, at(2), f), BAD_REQUEST);     // overlong '/'
    EXPECT_ERR(b.add("A", {"I2", std::string("\xE0\x80\xAF")}, at(2), f), BAD_REQUEST); // overlong (3 байти)
    EXPECT_ERR(b.add("A", {"I2", std::string("\xED\xA0\x80")}, at(2), f), BAD_REQUEST); // сурогат U+D800
    EXPECT_ERR(b.add("A", {"I2", std::string("\xF4\x90\x80\x80")}, at(2), f), BAD_REQUEST); // > U+10FFFF
    EXPECT_ERR(b.add("A", {"I2", std::string("\xFF")}, at(2), f), BAD_REQUEST);
    // Коректні 3- і 4-байтові символи проходять.
    EXPECT_OK(b.add("A", {"I_e", "€ і 😀"}, at(2), f), "ADDED;I_e");
    std::string emoji80;
    for (int i = 0; i < 80; ++i) emoji80 += "😀";   // 80 символів по 4 байти
    EXPECT_OK(b.add("A", {"I_m", emoji80}, at(2), f), "ADDED;I_m");
    EXPECT_ERR(b.add("A", {"I2", ""}, at(2), f), BAD_REQUEST);
    EXPECT_ERR(b.add("A", {"I-2", "ok"}, at(2), f), BAD_REQUEST);
    EXPECT_ERR(b.add("A", {std::string(17, 'X'), "ok"}, at(2), f), BAD_REQUEST);
    EXPECT_ERR(b.add("A", {"I2"}, at(2), f), BAD_REQUEST);

    // Уже є I1, I_e, I_m; ще 17 → рівно 20 ідей.
    for (int i = 2; i <= 18; ++i) EXPECT_OK(b.add("B", {"I" + std::to_string(i), "t"}, at(3), f), "ADDED;I" + std::to_string(i));
    EXPECT_ERR(b.add("B", {"I21", "t"}, at(4), f), BUSY);
}

static void vote_limit_and_skip() {
    Board b;
    std::vector<Transition> f;
    b.start({"5000", "5000"}, at(0), f);
    for (const char* id : {"I1", "I2", "I3", "I4"}) b.add("A", {id, "t"}, at(1), f);
    f.clear();
    b.advance_if_expired(at(5000));
    EXPECT_OK(b.vote("A", {"I1"}, at(5001), f), "VOTED;I1;2");
    EXPECT_OK(b.vote("A", {"I2"}, at(5002), f), "VOTED;I2;1");
    EXPECT_OK(b.vote("A", {"I3"}, at(5003), f), "VOTED;I3;0");
    EXPECT_ERR(b.vote("A", {"I4"}, at(5004), f), CONFLICT);
    EXPECT_ERR(b.vote("A", {"I1"}, at(5005), f), DUPLICATE);

    // Обидва дедлайни минули за один раз: два переходи в одному виклику.
    Board c;
    c.start({"5000", "5000"}, at(0), f);
    std::vector<Transition> t = c.advance_if_expired(at(60000));
    CHECK(t.size() == 2 && t[0].to == Phase::VOTING && t[1].to == Phase::CLOSED);

    // Збій tally.
    CHECK(c.claim_tally());
    c.set_results_failed();
    EXPECT_ERR(c.results({}, at(60001), f), HELPER_ERROR);
}

int main() {
    control_scenario();
    validation();
    vote_limit_and_skip();
    if (g_failed) {
        std::fprintf(stderr, "board_selftest: %d перевірок не пройшло\n", g_failed);
        return 1;
    }
    std::printf("board_selftest: OK\n");
    return 0;
}
