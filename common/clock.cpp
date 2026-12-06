#include "common/clock.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace {
const auto process_start = std::chrono::steady_clock::now();
}

double now_mono_ms() {
    const auto elapsed = std::chrono::steady_clock::now() - process_start;
    return std::chrono::duration<double, std::milli>(elapsed).count();
}

std::string now_iso() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto seconds = floor<std::chrono::seconds>(now);
    const auto millis = duration_cast<milliseconds>(now - seconds).count();
    const auto time = system_clock::to_time_t(seconds);
    std::tm local{};
    if (::localtime_r(&time, &local) == nullptr) {
        throw std::runtime_error("clock: localtime_r failed");
    }

    std::ostringstream stamp;
    stamp.imbue(std::locale::classic());
    stamp << std::put_time(&local, "%Y-%m-%dT%H:%M:%S")
          << '.' << std::setw(3) << std::setfill('0') << millis;
    return stamp.str();
}
