#pragma once

#include <chrono>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace bench {

using Milliseconds = std::chrono::duration<double, std::milli>;

struct ProbeTotals {
    std::uint64_t successes = 0;
    std::uint64_t errors = 0;
    Milliseconds successful_rtt{};
};

struct Metrics {
    int clients;
    std::uint64_t successes;
    std::uint64_t errors;
    double elapsed_seconds;
    std::optional<double> average_rtt_ms;
    double throughput_rps;
    double cpu_ms;
    std::uint64_t ram_kb;
};

std::uint64_t parse_cpu_ticks(std::string_view stat_line);
std::uint64_t parse_rss_kb(std::istream& status);
std::uint64_t read_cpu_ticks(pid_t server_pid);
std::uint64_t read_rss_kb(pid_t server_pid);
long cpu_ticks_per_second();

Metrics summarize(int clients, const ProbeTotals& totals,
                  std::chrono::duration<double> elapsed, std::uint64_t cpu_ticks_before,
                  std::uint64_t cpu_ticks_after, long ticks_per_second, std::uint64_t ram_kb);
void append_metrics_csv(const std::string& path, const Metrics& metrics);

}  // namespace bench
