// Інтерфейс з README §9, створений у каркасі M0, щоб усі писали під однакові сигнатури.
// Власник: Ростик. Реалізація — у цьому ж заголовку (inline) або common/clock.cpp. Змінювати сигнатури лише через коміт contract: (README §10).
#pragma once

#include <string>

double now_mono_ms();       // steady_clock від старту процесу
std::string now_iso();      // локальний час з мілісекундами
