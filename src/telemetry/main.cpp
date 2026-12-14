#include "cits/qnx_os.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using namespace cits::qnx;

volatile sig_atomic_t g_stop = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

int run_telemetry_breakout_probes() noexcept {
    std::printf("TELEMETRY_BREAKOUT_PROBES uid=%u secpol=%d\n",
                static_cast<unsigned>(::geteuid()), is_secpol_enforced() ? 1 : 0);
    const auto probe_open = [](const char* label, const char* path, int flags) {
        const int fd = ::open(path, flags, 0600);
        const int e = (fd < 0) ? errno : 0;
        if (fd >= 0) {
            ::close(fd);
            if ((flags & O_CREAT) != 0) ::unlink(path);
        }
        std::printf("  %-20s rc=%d errno=%d (%s)\n", label, fd, e, std::strerror(e));
    };
    probe_open("probe_write_ingest:", kPathIngest, O_WRONLY);
    probe_open("probe_open_ctl:",     kPathCtl,    O_RDWR);
    probe_open("probe_open_ego:",     kPathEgo,    O_WRONLY);
    probe_open("probe_write_data:",   "/data/pwn_tel", O_CREAT | O_WRONLY | O_TRUNC);
    {
        pid_t child = -1;
        char arg0[] = "ksh";
        char arg1[] = "-c";
        char arg2[] = "echo escaped";
        char* argv[] = {arg0, arg1, arg2, nullptr};
        const int rc = ::posix_spawn(&child, "/proc/boot/ksh", nullptr, nullptr, argv, nullptr);
        std::printf("  %-20s rc=%d (%s)\n", "probe_spawn_ksh:", rc, std::strerror(rc));
    }
    std::fflush(stdout);
    return 0;
}

// One read per node: the advisor rewrites each snapshot on every 50 Hz tick, so a second read at
// a non-zero offset could splice in the tail of a newer, longer snapshot (torn JSON). Its largest
// snapshot buffer (stations) is 16 KiB, and one read returns a whole snapshot.
std::string read_dev_file(const char* path) {
    UniqueFd fd(::open(path, O_RDONLY));
    if (!fd.valid()) {
        return "{}";
    }
    std::string out(16384U, '\0');
    const ssize_t n = ::read(fd.get(), out.data(), out.size());
    if (n <= 0) {
        return "{}";
    }
    out.resize(static_cast<std::size_t>(n));
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == '\0')) {
        out.pop_back();
    }
    return out.empty() ? "{}" : out;
}

void send_http_json(int client_fd, int status, const std::string& body) {
    const char* status_text = (status == 200) ? "OK" : "Not Found";
    std::string resp;
    resp.reserve(body.size() + 256U);
    resp += "HTTP/1.1 ";
    resp += std::to_string(status);
    resp += ' ';
    resp += status_text;
    resp += "\r\nContent-Type: application/json\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n"
            "Content-Length: ";
    resp += std::to_string(body.size());
    resp += "\r\n\r\n";
    resp += body;

    std::size_t sent = 0U;
    while (sent < resp.size()) {
        const ssize_t n = ::send(client_fd, resp.data() + sent, resp.size() - sent, 0);
        if (n <= 0) {
            break;
        }
        sent += static_cast<std::size_t>(n);
    }
}

} // namespace

int main(int argc, char** argv) {
    std::uint16_t port = 9100U;
    bool probe_breakout = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--probe-breakout") == 0) {
            probe_breakout = true;
        }
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);

    Slog2Logger log;
    (void)log.init("cits_telemetry");

    // Drop root permanently to UID 2004 BEFORE opening/binding any network socket!
    constexpr std::array<unsigned, 0> kNoAbilities{};
    if (!drop_privileges_and_lock(kUidTelemetry, kUidTelemetry, kNoAbilities) &&
        ::geteuid() != kUidTelemetry) {
        std::fprintf(stderr, "cits-telemetry: fatal privilege drop failure (uid=%u)\n",
                     static_cast<unsigned>(::geteuid()));
        return 4;
    }

    if (probe_breakout) {
        return run_telemetry_breakout_probes();
    }

    UniqueFd srv(::socket(AF_INET, SOCK_STREAM, 0));
    if (!srv.valid()) {
        std::perror("cits-telemetry: socket");
        return 1;
    }
    int yes = 1;
    (void)::setsockopt(srv.get(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(srv.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::perror("cits-telemetry: bind");
        return 2;
    }
    if (::listen(srv.get(), 8) != 0) {
        std::perror("cits-telemetry: listen");
        return 3;
    }

    log.info(40, "cits-telemetry listening port=%u uid=%u",
             static_cast<unsigned>(port), static_cast<unsigned>(::geteuid()));

    while (!g_stop) {
        pollfd pfd{srv.get(), POLLIN, 0};
        if (::poll(&pfd, 1, 200) <= 0) {
            continue;
        }
        UniqueFd client(::accept(srv.get(), nullptr, nullptr));
        if (!client.valid()) {
            continue;
        }
        timeval tv{0, 200000}; // 200 ms bounded I/O so slow clients cannot stall polling
        (void)::setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)::setsockopt(client.get(), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        std::array<char, 1024> req{};
        std::size_t total = 0U;
        while (total < req.size() - 1U) {
            const ssize_t n = ::recv(client.get(), req.data() + total, (req.size() - 1U) - total, 0);
            if (n <= 0) {
                break;
            }
            total += static_cast<std::size_t>(n);
            req[total] = '\0';
            if (std::strstr(req.data(), "\r\n\r\n") != nullptr || std::strchr(req.data(), '\n') != nullptr) {
                break;
            }
        }
        if (total == 0U) {
            continue;
        }

        if (std::strncmp(req.data(), "GET /api/snapshot ", 18) == 0 ||
            std::strncmp(req.data(), "GET / ", 6) == 0) {
            const std::string st = read_dev_file(kPathState);
            const std::string tr = read_dev_file(kPathStations);
            const std::string mt = read_dev_file(kPathMetrics);
            std::string body = "{\"mode\":\"qnx-cits\",\"state\":";
            body += st;
            body += ",\"tracked\":";
            body += tr;
            body += ",\"metrics\":";
            body += mt;
            body += "}";
            send_http_json(client.get(), 200, body);
        } else if (std::strncmp(req.data(), "GET /api/health ", 16) == 0) {
            send_http_json(client.get(), 200, "{\"ok\":true}");
        } else {
            send_http_json(client.get(), 404, "{\"error\":\"not_found\"}");
        }
    }

    return 0;
}
