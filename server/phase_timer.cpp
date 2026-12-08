// Власник: Назар.
#include "server/phase_timer.hpp"

#include <utility>

PhaseTimer::PhaseTimer(board::Board& b, OnFired on_fired, OnTally on_tally)
    : board_(b), on_fired_(std::move(on_fired)), on_tally_(std::move(on_tally)) {}

PhaseTimer::~PhaseTimer() { stop(); }

void PhaseTimer::start() {
    std::lock_guard<std::mutex> lk(m_);
    if (th_.joinable()) return;
    stop_ = false;
    th_ = std::thread(&PhaseTimer::loop, this);
}

void PhaseTimer::notify() {
    {
        std::lock_guard<std::mutex> lk(m_);
        kicked_ = true;
    }
    cv_.notify_one();
}

void PhaseTimer::stop() {
    // Потік забираємо з th_ під m_: якщо stop() викличуть двічі одночасно, join зробить лише один.
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(m_);
        stop_ = true;
        if (th_.joinable() && th_.get_id() != std::this_thread::get_id()) t = std::move(th_);
    }
    cv_.notify_one();
    if (t.joinable()) t.join();
}

void PhaseTimer::loop() {
    std::unique_lock<std::mutex> lk(m_);
    while (!stop_) {
        // Дедлайн беремо під m_: notify() між цим рядком і очікуванням не загубиться (kicked_).
        auto deadline = board_.next_deadline();
        auto woken = [this] { return stop_ || kicked_; };
        if (deadline) {
            cv_.wait_until(lk, *deadline, woken);   // прокинеться за дедлайном або за notify()
        } else {
            cv_.wait(lk, woken);                    // IDLE або CLOSED: чекаємо лише notify()
        }
        if (stop_) break;
        kicked_ = false;

        // Далі працюємо без m_, щоб notify() з інших потоків не блокувався на розсилці чи підрахунку.
        lk.unlock();
        std::vector<board::Transition> fired = board_.advance_if_expired(board::Clock::now());
        if (!fired.empty() && on_fired_) on_fired_(fired);
        if (board_.claim_tally() && on_tally_) on_tally_();
        lk.lock();
    }
}
