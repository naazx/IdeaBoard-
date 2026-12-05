// Власник: Назар.
// PhaseTimer — окремий потік, який змінює фази за дедлайном (README §7).
// Чекає cv.wait_until(найближчий дедлайн) на steady_clock, без sleep і без опитування.
// Також саме цей потік запускає підрахунок у TallyService після переходу в CLOSED,
// тому клієнтські потоки ніколи не блокуються на підрахунку.
#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "server/board.hpp"

class PhaseTimer {
public:
    // on_fired: розіслати EVT;PHASE для виконаних переходів (викликається без жодного mutex).
    // on_tally: виконати підрахунок (передати дані в tally, викликати board.set_results*). Блокуючий.
    using OnFired = std::function<void(const std::vector<board::Transition>&)>;
    using OnTally = std::function<void()>;

    PhaseTimer(board::Board& b, OnFired on_fired, OnTally on_tally);
    ~PhaseTimer();
    PhaseTimer(const PhaseTimer&) = delete;
    PhaseTimer& operator=(const PhaseTimer&) = delete;

    void start();
    // Розбудити потік: після START (з'явився дедлайн) або коли перехід у CLOSED
    // виконав клієнтський потік (треба забрати підрахунок).
    void notify();
    void stop();   // можна викликати повторно

private:
    void loop();

    board::Board& board_;
    OnFired on_fired_;
    OnTally on_tally_;

    std::mutex m_;
    std::condition_variable cv_;
    bool kicked_ = false;
    bool stop_ = false;
    std::thread th_;
};
