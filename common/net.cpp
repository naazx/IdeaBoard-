#include "common/net.hpp"

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>

namespace net {

namespace {

using Clock = std::chrono::steady_clock;

}  // namespace

LineReader::LineReader(int fd, std::size_t max_line) : fd_(fd), max_line_(max_line) {}

ReadStatus LineReader::next(std::string& out, int timeout_ms) {
    const bool has_deadline = timeout_ms >= 0;
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(has_deadline ? timeout_ms : 0);

    while (true) {
        std::size_t pos = buf_.find('\n');
        if (pos != std::string::npos) {
            if (pos + 1 > max_line_) return ReadStatus::TooLong;
            std::size_t len = pos;
            if (len > 0 && buf_[len - 1] == '\r') --len;
            out.assign(buf_, 0, len);
            buf_.erase(0, pos + 1);
            return ReadStatus::Line;
        }
        if (buf_.size() >= max_line_) return ReadStatus::TooLong;

        if (has_deadline) {
            auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) return ReadStatus::Timeout;
            pollfd p{fd_, POLLIN, 0};
            int r = poll(&p, 1, static_cast<int>(left));
            if (r == 0) continue;
            if (r < 0) {
                if (errno == EINTR) continue;
                return ReadStatus::Error;
            }
        }

        char tmp[4096];
        ssize_t n = read(fd_, tmp, sizeof(tmp));
        if (n > 0) {
            buf_.append(tmp, static_cast<std::size_t>(n));
            continue;
        }
        if (n == 0) return ReadStatus::Eof;
        if (errno == EINTR) continue;
        return ReadStatus::Error;
    }
}

bool send_all(int sock, std::string_view data) {
    const char* p = data.data();
    std::size_t left = data.size();
    while (left > 0) {
        ssize_t n = send(sock, p, left, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += n;
        left -= static_cast<std::size_t>(n);
    }
    return true;
}

bool write_all(int fd, std::string_view data) {
    const char* p = data.data();
    std::size_t left = data.size();
    while (left > 0) {
        ssize_t n = write(fd, p, left);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += n;
        left -= static_cast<std::size_t>(n);
    }
    return true;
}

}  // namespace net
