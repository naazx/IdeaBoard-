#include "common/journal.hpp"
#include "common/net.hpp"
#include "common/protocol.hpp"
#include "tally/tally.hpp"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kMaxFrameSize = 4096;  // README §6.2, разом із LF.

struct Options {
    std::filesystem::path results_dir;
    std::filesystem::path logs_dir;
};

struct TallyData {
    std::vector<Idea> ideas;
    std::vector<std::pair<std::string, std::string>> votes;
};

struct Reply {
    std::string line;
    std::string result = "OK";
    bool stop = false;
};

bool parse_options(int argc, char* argv[], Options& options) {
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc || argv[i + 1][0] == '\0') return false;
        const std::string_view flag = argv[i];
        if (flag == "--results" && options.results_dir.empty()) {
            options.results_dir = argv[i + 1];
        } else if (flag == "--logs" && options.logs_dir.empty()) {
            options.logs_dir = argv[i + 1];
        } else {
            return false;
        }
    }
    return !options.results_dir.empty() && !options.logs_dir.empty();
}

void log_tally(std::string_view ref, std::string_view op, std::string_view result) {
    // Спільна реалізація журналу з'являється після інтеграції гілки Ростика.
#if __has_include("common/journal.cpp")
    journal::log("-", ref, op, result);
#else
    (void)ref;
    (void)op;
    (void)result;
#endif
}

bool parse_sequence(std::string_view field, std::uint64_t& sequence) {
    if (field.empty() || field.front() == '0') return false;
    const char* end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, sequence);
    return result.ec == std::errc{} && result.ptr == end;
}

constexpr std::string_view kIdeaIdChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";

bool valid_idea_id(std::string_view id) {
    return !id.empty() && id.size() <= 16 && id.find_first_not_of(kIdeaIdChars) == std::string_view::npos;
}

bool valid_probe_token(std::string_view token) {
    constexpr std::string_view chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
    return !token.empty() && token.size() <= 32 && token.find_first_not_of(chars) == std::string_view::npos;
}

bool valid_client_id(std::string_view id) {
    return id == "A" || id == "B" || id == "C" || id == "L10" ||
           (id.size() == 2 && id[0] == 'L' && id[1] >= '1' && id[1] <= '9');
}

const Idea* find_idea(const TallyData& data, std::string_view id) {
    const auto it = std::find_if(data.ideas.begin(), data.ideas.end(), [&id](const Idea& idea) {
        return std::string_view(idea.id) == id;
    });
    return it == data.ideas.end() ? nullptr : &*it;
}

Reply command_error(const std::string& sequence, proto::Err error) {
    const char* code = proto::to_string(error);
    return {proto::make_line({"ACK", sequence, "ERR", code}), std::string("ERR:") + code};
}

void write_ranking_file(const std::filesystem::path& destination, std::string_view contents) {
    // Публікуємо готовий CSV одним rename у тому самому каталозі.
    const std::string name_template = (destination.parent_path() / ".ranking.csv.XXXXXX").string();
    std::string temp_path;
    int fd;
    do {
        temp_path = name_template;
        fd = mkstemp(temp_path.data());
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "create ranking file");

    int error = net::write_all(fd, contents) ? 0 : errno;
    if (close(fd) < 0 && error == 0) error = errno;
    if (error == 0) {
        int renamed;
        do {
            renamed = rename(temp_path.c_str(), destination.c_str());
        } while (renamed < 0 && errno == EINTR);
        if (renamed == 0) return;
        error = errno;
    }

    if (unlink(temp_path.c_str()) < 0 && errno != ENOENT) {
        std::perror("tally: could not remove temporary ranking file");
    }
    throw std::system_error(error, std::generic_category(), "write ranking.csv");
}

Reply finish_tally(const std::string& sequence, const TallyData& data, const std::filesystem::path& results_dir) {
    const auto ranking = compute_ranking(data.ideas, data.votes);
    std::ostringstream csv;
    csv << "rank,idea_id,author,votes,top3,text\n";
    std::string scores;
    std::string top3;
    for (const RankRow& row : ranking) {
        const Idea& idea = *find_idea(data, row.id);  // compute_ranking повертає лише ID зі списку ідей.
        const bool in_top3 = row.rank <= 3;
        csv << row.rank << ',' << idea.id << ',' << idea.author << ',' << row.votes << ','
            << (in_top3 ? "yes" : "no") << ",\"";
        for (const char ch : idea.text) {
            if (ch == '"') csv << '"';
            csv << ch;
        }
        csv << "\"\n";

        if (!scores.empty()) scores += ',';
        scores += row.id + '=' + std::to_string(row.votes);
        if (in_top3) {
            if (!top3.empty()) top3 += ',';
            top3 += row.id;
        }
    }
    if (!csv) throw std::runtime_error("could not format ranking.csv");

    Reply reply{proto::make_line({"ACK", sequence, "OK", std::to_string(data.votes.size()), scores, top3})};
    if (reply.line.size() > kMaxFrameSize) throw std::runtime_error("TALLY ACK exceeds 4096 bytes");
    write_ranking_file(results_dir / "ranking.csv", csv.str());
    return reply;
}

Reply handle_command(const std::vector<std::string>& fields, TallyData& data,
                     const std::filesystem::path& results_dir) {
    const std::string& sequence = fields[1];
    const std::string& op = fields[2];

    if (op == "PING") {
        if (fields.size() == 3) {
            return {proto::make_line({"ACK", sequence, "OK", "READY", std::to_string(getpid())})};
        }
    } else if (op == "PROBE") {
        if (fields.size() == 4 && valid_probe_token(fields[3])) {
            return {proto::make_line({"ACK", sequence, "OK", fields[3]}), "OK:" + fields[3]};
        }
    } else if (op == "BEGIN") {
        if (fields.size() == 3) {
            data.ideas.clear();
            data.votes.clear();
            return {proto::make_line({"ACK", sequence, "OK"})};
        }
    } else if (op == "IDEA") {
        if (fields.size() == 6 && valid_idea_id(fields[3]) && valid_client_id(fields[4]) &&
            !fields[5].empty() && fields[5].find('|') == std::string::npos) {
            if (find_idea(data, fields[3])) return command_error(sequence, proto::Err::DUPLICATE);
            data.ideas.push_back({fields[3], fields[4], fields[5]});
            return {proto::make_line({"ACK", sequence, "OK"})};
        }
    } else if (op == "VOTE") {
        if (fields.size() == 5 && valid_client_id(fields[3]) && find_idea(data, fields[4])) {
            data.votes.emplace_back(fields[3], fields[4]);
            return {proto::make_line({"ACK", sequence, "OK"})};
        }
    } else if (op == "TALLY") {
        if (fields.size() == 3) return finish_tally(sequence, data, results_dir);
    } else if (op == "END") {
        if (fields.size() == 3) {
            return {proto::make_line({"ACK", sequence, "OK", "BYE"}), "OK", true};
        }
    } else {
        return command_error(sequence, proto::Err::UNKNOWN_OP);
    }

    return command_error(sequence, proto::Err::BAD_REQUEST);
}

int run_tally(const std::filesystem::path& results_dir) {
    net::LineReader reader(STDIN_FILENO, kMaxFrameSize);
    std::uint64_t last_sequence = 0;
    std::string line;
    TallyData data;

    for (;;) {
        const net::ReadStatus status = reader.next(line);
        if (status == net::ReadStatus::Eof) {
            log_tally("-", "TALLY_DOWN", "EOF");
            return 0;
        }
        if (status != net::ReadStatus::Line) {
            std::fputs("tally: could not read a command line\n", stderr);
            log_tally("-", "TALLY_DOWN", "ERR:BAD_REQUEST");
            return 1;
        }

        const auto fields = proto::split(line, ';');
        std::uint64_t sequence = 0;
        if (fields.size() < 2 || !parse_sequence(fields[1], sequence)) {
            std::fputs("tally: invalid command sequence\n", stderr);
            log_tally("-", "TALLY_DOWN", "ERR:BAD_REQUEST");
            return 1;
        }

        const bool sequence_ok = last_sequence == 0 ? sequence == 1 : sequence > last_sequence;
        const bool valid_frame = fields.size() >= 3 && fields[0] == "CMD" && !fields[2].empty() &&
                                 line.find('\r') == std::string::npos;
        const std::string ref = "CMD:" + fields[1];
        const std::string_view op = valid_frame ? std::string_view(fields[2]) : "-";
        Reply reply;
        try {
            if (sequence_ok && valid_frame) {
                last_sequence = sequence;
                reply = handle_command(fields, data, results_dir);
            } else {
                reply = command_error(fields[1], proto::Err::BAD_REQUEST);
            }
        } catch (const std::exception&) {
            log_tally(ref, op, "ERR:HELPER_ERROR");
            log_tally("-", "TALLY_DOWN", "ERR:HELPER_ERROR");
            throw;
        }

        log_tally(ref, op, reply.result);
        if (!net::write_all(STDOUT_FILENO, reply.line)) {
            const int error = errno;
            std::perror("tally: could not write ACK");
            log_tally("-", "TALLY_DOWN", error == EPIPE ? "EPIPE" : "ERR:HELPER_ERROR");
            return 1;
        }
        if (reply.stop) {
            log_tally("-", "TALLY_DOWN", "OK");
            return 0;
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        Options options;
        if (!parse_options(argc, argv, options)) {
            std::fputs("usage: tally --results DIR --logs DIR\n", stderr);
            return 1;
        }
#if __has_include("common/journal.cpp")
        journal::init((options.logs_dir / "journal_tally.csv").string(), "tally");
#endif
        log_tally("-", "TALLY_UP", "OK");
        return run_tally(options.results_dir);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "tally: %s\n", error.what());
        return 1;
    }
}
