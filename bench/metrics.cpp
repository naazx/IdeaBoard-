#include "bench/metrics.hpp"

#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace bench {
namespace {

std::uint64_t parse_unsigned(const std::string& token, const char* field) {
    const char* const end = token.data() + token.size();
    std::uint64_t value = 0;
    const auto result = std::from_chars(token.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        throw std::runtime_error(std::string("bench: invalid ") + field);
    }
    return value;
}

std::ifstream open_proc_file(pid_t pid, const char* name) {
    if (pid <= 0) {
        throw std::invalid_argument("bench: invalid server PID");
    }
    const std::string path = "/proc/" + std::to_string(pid) + '/' + name;
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("bench: cannot read " + path);
    }
    return input;
}

}  // namespace

std::uint64_t parse_cpu_ticks(std::string_view stat_line) {
    // Поле comm у дужках може саме містити пробіли й дужки.
    const auto open = stat_line.find('(');
    const auto close = stat_line.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || open >= close) {
        throw std::runtime_error("bench: invalid /proc stat line");
    }

    std::istringstream fields{std::string(stat_line.substr(close + 1))};
    fields.imbue(std::locale::classic());
    std::string ignored;
    for (int field = 3; field < 14; ++field) {
        fields >> ignored;
    }
    std::string user;
    std::string system;
    if (!(fields >> user >> system)) {
        throw std::runtime_error("bench: missing utime or stime in /proc stat");
    }

    const auto user_ticks = parse_unsigned(user, "utime");
    const auto system_ticks = parse_unsigned(system, "stime");
    if (system_ticks > std::numeric_limits<std::uint64_t>::max() - user_ticks) {
        throw std::runtime_error("bench: CPU tick sum overflow");
    }
    return user_ticks + system_ticks;
}

std::uint64_t parse_rss_kb(std::istream& status) {
    std::string line;
    while (std::getline(status, line)) {
        if (line.compare(0, 6, "VmRSS:") != 0) {
            continue;
        }

        std::istringstream fields(line.substr(6));
        fields.imbue(std::locale::classic());
        std::string value;
        std::string unit;
        if (!(fields >> value >> unit) || unit != "kB") {
            throw std::runtime_error("bench: invalid VmRSS in /proc status");
        }
        return parse_unsigned(value, "VmRSS");
    }
    throw std::runtime_error("bench: missing VmRSS in /proc status");
}

std::uint64_t read_cpu_ticks(pid_t server_pid) {
    auto input = open_proc_file(server_pid, "stat");
    // Ім'я процесу в полі comm може містити навіть перенесення рядка.
    std::ostringstream contents;
    contents << input.rdbuf();
    return parse_cpu_ticks(contents.str());
}

std::uint64_t read_rss_kb(pid_t server_pid) {
    auto status = open_proc_file(server_pid, "status");
    return parse_rss_kb(status);
}

long cpu_ticks_per_second() {
    const long ticks = ::sysconf(_SC_CLK_TCK);
    if (ticks <= 0) {
        throw std::runtime_error("bench: cannot determine CPU ticks per second");
    }
    return ticks;
}

Metrics summarize(int clients, const ProbeTotals& totals,
                  std::chrono::duration<double> elapsed, std::uint64_t cpu_ticks_before,
                  std::uint64_t cpu_ticks_after, long ticks_per_second, std::uint64_t ram_kb) {
    const double seconds = elapsed.count();
    if (!std::isfinite(seconds) || seconds <= 0 || ticks_per_second <= 0 ||
        cpu_ticks_after < cpu_ticks_before) {
        throw std::invalid_argument("bench: invalid measurement interval");
    }

    Metrics metrics{clients, totals.successes, totals.errors, seconds, std::nullopt,
                    totals.successes / seconds,
                    (cpu_ticks_after - cpu_ticks_before) * 1000.0 / ticks_per_second, ram_kb};
    if (totals.successes != 0) {
        metrics.average_rtt_ms = totals.successful_rtt.count() / totals.successes;
    }
    return metrics;
}

void append_metrics_csv(const std::string& path, const Metrics& metrics) {
    std::ofstream output(path, std::ios::app | std::ios::ate);
    output.imbue(std::locale::classic());
    const auto position = output.tellp();
    if (position == std::streampos(-1)) {
        throw std::runtime_error("bench: cannot open " + path);
    }
    if (position == std::streampos(0)) {
        output << "N,S,E,T_s,rtt_avg_ms,throughput_rps,cpu_ms,ram_kb\n";
    }

    output << std::fixed << std::setprecision(6)
           << metrics.clients << ',' << metrics.successes << ',' << metrics.errors << ','
           << metrics.elapsed_seconds << ',';
    if (metrics.average_rtt_ms) {
        output << *metrics.average_rtt_ms;
    }
    output << ',' << metrics.throughput_rps << ',' << metrics.cpu_ms << ',' << metrics.ram_kb << '\n';
    output.close();
    if (!output) {
        throw std::runtime_error("bench: cannot write " + path);
    }
}

}  // namespace bench
