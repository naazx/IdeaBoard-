#include "common/journal.hpp"

#include "common/clock.hpp"

#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <locale>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <unistd.h>

namespace journal {
namespace {
std::mutex journal_mutex;
std::ofstream journal_file;
std::string journal_role;

void write_field(std::ostream& out, std::string_view value) {
    if (value.find_first_of(",\"\r\n") == std::string_view::npos) {
        out << value;
        return;
    }

    out << '"';
    for (const char ch : value) {
        if (ch == '"') {
            out << '"';
        }
        out << ch;
    }
    out << '"';
}
}

void init(const std::string& path, const std::string& role) {
    std::lock_guard<std::mutex> lock(journal_mutex);
    std::ofstream file(path);
    file.imbue(std::locale::classic());
    file << "time_iso,mono_ms,pid,role,client_id,ref,op,result\n" << std::flush;
    if (!file) {
        throw std::runtime_error("journal: cannot write " + path);
    }

    journal_role = role;
    journal_file = std::move(file);
}

void log(std::string_view client_id, std::string_view ref,
         std::string_view op, std::string_view result) {
    std::lock_guard<std::mutex> lock(journal_mutex);
    if (!journal_file.is_open()) {
        throw std::logic_error("journal: call init before log");
    }

    journal_file << now_iso() << ',' << std::fixed << std::setprecision(3)
                 << now_mono_ms() << ',' << ::getpid();
    for (const std::string_view field : {std::string_view(journal_role), client_id, ref, op, result}) {
        journal_file << ',';
        write_field(journal_file, field);
    }
    journal_file << '\n' << std::flush;
    if (!journal_file) {
        throw std::runtime_error("journal: cannot write entry");
    }
}
}
