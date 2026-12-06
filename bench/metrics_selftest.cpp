#include "bench/metrics.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

}  // namespace

int main() {
    char csv_path[] = "/tmp/ideaboard-bench-XXXXXX";
    const int csv_fd = ::mkstemp(csv_path);
    if (csv_fd < 0) {
        std::perror("mkstemp");
        return 1;
    }
    if (::close(csv_fd) != 0) {
        std::perror("close");
        std::remove(csv_path);
        return 1;
    }

    int exit_code = 0;
    try {
        require(bench::parse_cpu_ticks("42 (name ) with\nspace) S 4 5 6 7 8 9 10 11 12 13 40 2") == 42,
                "utime and stime with a complex comm field");
        std::istringstream status("Name:\ttest\nVmHWM:\t8192 kB\nVmRSS:\t4096 kB\n");
        require(bench::parse_rss_kb(status) == 4096, "VmRSS differs from VmHWM");

        using Seconds = std::chrono::duration<double>;
        const bench::ProbeTotals totals{8, 2, bench::Milliseconds{12}};
        const auto metrics = bench::summarize(1, totals, Seconds{2}, 100, 105, 100, 4096);
        require(metrics.average_rtt_ms == 1.5 && metrics.throughput_rps == 4 && metrics.cpu_ms == 50,
                "averages, throughput and CPU conversion");
        const auto failed = bench::summarize(1, {0, 10, {}}, Seconds{1}, 105, 105, 100, 4096);
        require(!failed.average_rtt_ms && failed.throughput_rps == 0, "all PROBE attempts failed");

        bench::append_metrics_csv(csv_path, metrics);
        bench::append_metrics_csv(csv_path, failed);
        std::ifstream csv(csv_path);
        std::string row;
        require(static_cast<bool>(std::getline(csv, row)) &&
                    row == "N,S,E,T_s,rtt_avg_ms,throughput_rps,cpu_ms,ram_kb", "CSV header");
        require(static_cast<bool>(std::getline(csv, row)) &&
                    row == "1,8,2,2.000000,1.500000,4.000000,50.000000,4096", "CSV first series");
        require(static_cast<bool>(std::getline(csv, row)) &&
                    row == "1,0,10,1.000000,,0.000000,0.000000,4096", "CSV second series");
        require(!std::getline(csv, row) && csv.eof(), "exactly one CSV header and two series");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "metrics_selftest: %s\n", error.what());
        exit_code = 1;
    }

    if (std::remove(csv_path) != 0) {
        std::perror("remove");
        return 1;
    }
    return exit_code;
}
