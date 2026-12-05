// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Арсен. Реалізація — у tally/tally.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <string>
#include <utility>
#include <vector>

// Чиста логіка, без I/O.
struct Idea { std::string id, author, text; };
struct RankRow { int rank; std::string id; int votes; };
std::vector<RankRow> compute_ranking(const std::vector<Idea>& ideas,
                                     const std::vector<std::pair<std::string, std::string>>& votes); // (client, idea)
