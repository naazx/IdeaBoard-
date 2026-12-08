// Власник: Назар.
// Обслуговування клієнтських з'єднань (README §5, §7):
//  - Connection: один TCP-сокет клієнта + mutex запису (RES і EVT з різних потоків не перемішуються);
//  - Registry: реєстр з'єднань, прив'язка client_id, розсилка EVT;
//  - serve_connection: цикл одного з'єднання (окремий потік), обробка REQ;
//  - broadcast_transitions / run_tally: розсилка EVT;PHASE і підрахунок у TallyService.
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "server/board.hpp"

class HelperLink;
class PhaseTimer;

constexpr std::size_t kMaxConnections = 16;   // A, B, C + L1…L10 + запас (README §5.5)
constexpr int kProbeTimeoutMs = 10000;        // README §6.3
constexpr int kTallyTimeoutMs = 5000;

class Connection {
public:
    Connection(int fd, std::uint64_t number) : fd_(fd), number_(number) {}
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    int fd() const { return fd_; }
    std::uint64_t number() const { return number_; }   // порядковий номер з'єднання (для журналу)

    // Надіслати один рядок протоколу (з LF). Потокобезпечно. false — клієнт недоступний,
    // тоді сокет закривається в обидва боки, і потік читання цього з'єднання завершиться.
    bool send_line(std::string_view line);

    // Розбудити потік читання (recv поверне 0) — під час зупинки сервера або для повільного клієнта.
    void shutdown_both();

    // client_id після успішного HELLO (порожній до HELLO). Змінюється лише під mutex реєстру.
    std::string client_id;

private:
    int fd_;
    std::uint64_t number_;
    std::mutex write_mtx_;
    std::atomic<bool> broken_{false};
};

class Registry {
public:
    // false — забагато з'єднань.
    bool add(const std::shared_ptr<Connection>& c);
    void remove(const std::shared_ptr<Connection>& c);   // також звільняє client_id

    // Прив'язати client_id до з'єднання. false — цей ID уже зайнятий іншим з'єднанням (DUPLICATE).
    bool bind_id(const std::shared_ptr<Connection>& c, const std::string& id);

    // Надіслати рядок усім з'єднанням після HELLO. Mutex реєстру не тримається під час send.
    void broadcast(std::string_view line);

    void shutdown_all();   // розбудити всі потоки з'єднань (зупинка сервера)
    std::size_t size() const;

private:
    mutable std::mutex mtx_;
    std::vector<std::shared_ptr<Connection>> conns_;
};

// Усе спільне, що потрібно потокам з'єднань і таймеру.
struct ServerContext {
    board::Board& board;
    HelperLink& helper;
    Registry& registry;
    PhaseTimer* timer = nullptr;   // задається після створення таймера
};

// Цикл одного з'єднання: читає рядки, відповідає, розсилає EVT. Повертається після QUIT, EOF або помилки.
void serve_connection(ServerContext& ctx, const std::shared_ptr<Connection>& conn);

// Розіслати EVT;PHASE для переходів і записати їх у журнал. Викликається без жодного mutex.
void broadcast_transitions(ServerContext& ctx, const std::vector<board::Transition>& fired);

// Передати ідеї й голоси в tally, отримати рейтинг, розіслати EVT;RESULT_READY або EVT;RESULT_FAILED.
// Викликає лише потік таймера (після claim_tally()).
void run_tally(ServerContext& ctx);
