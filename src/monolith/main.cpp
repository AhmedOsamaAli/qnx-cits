#include "cits/advisor_fsm.hpp"
#include "cits/ipc_contract.hpp"
#include "cits/qnx_os.hpp"
#include "cits/v2x_security.hpp"
#include "cits/vanetza_decoder.hpp"

#include <array>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using namespace cits;
using namespace cits::ipc;
using namespace cits::parser;
using namespace cits::qnx;

volatile sig_atomic_t g_stop = 0;

void handle_signal(int) noexcept {
    g_stop = 1;
}

[[noreturn]] void trigger_controlled_sigsegv() noexcept {
    volatile int* null_ptr = nullptr;
    *null_ptr = 0xDEAD;
    ::_exit(139);
}

void send_http_json(int client_fd, const std::string& body) {
    std::string resp;
    resp.reserve(body.size() + 256U);
    resp += "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json\r\n"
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

// A/B Baseline: IDENTICAL Vanetza decoder + AdvisorEngine in ONE unisolated process!
// Receiving the exact same crash-injection packet kills BOTH decoder AND safety advisor.
int main(int argc, char** argv) {
    std::uint16_t udp_port = 8948U;
    std::uint16_t http_port = 9101U;
    std::int32_t ego_lat = 481371540;
    std::int32_t ego_lon = 115761240;
    std::int32_t ego_speed = 2500;
    std::int32_t ego_hdg = 0;
    bool allow_fault_inject = false;
    const char* trust_dir = nullptr;
    bool require_signed = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--udp-port") == 0 && i + 1 < argc) {
            udp_port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--http-port") == 0 && i + 1 < argc) {
            http_port = static_cast<std::uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--ego-speed") == 0 && i + 1 < argc) {
            ego_speed = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--allow-fault-inject") == 0) {
            allow_fault_inject = true;
        } else if (std::strcmp(argv[i], "--trust-dir") == 0 && i + 1 < argc) {
            trust_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--require-signed") == 0) {
            require_signed = true;
        }
    }

    // Same signature policy as the isolated stack so the A/B comparison sees identical traffic.
    std::unique_ptr<v2x::V2xVerifier> verifier;
    if (trust_dir != nullptr) {
        std::string error;
        verifier = v2x::V2xVerifier::load(trust_dir, error);
        if (!verifier) {
            std::fprintf(stderr, "monolith: fatal: %s\n", error.c_str());
            return 4;
        }
    }
    if (require_signed && !verifier) {
        std::fprintf(stderr, "monolith: fatal: --require-signed needs --trust-dir\n");
        return 4;
    }
    const SecurityPolicy security{verifier.get(), require_signed};

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);

    UniqueFd udp_fd(::socket(AF_INET, SOCK_DGRAM, 0));
    UniqueFd http_fd(::socket(AF_INET, SOCK_STREAM, 0));
    if (!udp_fd.valid() || !http_fd.valid()) {
        std::perror("monolith: socket");
        return 1;
    }
    int yes = 1;
    (void)::setsockopt(udp_fd.get(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    (void)::setsockopt(http_fd.get(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in uaddr{};
    uaddr.sin_family = AF_INET;
    uaddr.sin_port = htons(udp_port);
    uaddr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(udp_fd.get(), reinterpret_cast<sockaddr*>(&uaddr), sizeof(uaddr)) != 0) {
        std::perror("monolith: udp bind");
        return 2;
    }

    sockaddr_in haddr{};
    haddr.sin_family = AF_INET;
    haddr.sin_port = htons(http_port);
    haddr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(http_fd.get(), reinterpret_cast<sockaddr*>(&haddr), sizeof(haddr)) != 0 ||
        ::listen(http_fd.get(), 4) != 0) {
        std::perror("monolith: http bind/listen");
        return 3;
    }

    AdvisorEngine engine(1U);
    const std::uint64_t t0 = monotonic_now_ns();
    SupervisorCtlRequest start{};
    start.magic = kContractMagic;
    start.version = kContractVersion;
    start.op = static_cast<std::uint8_t>(SupervisorCtlOp::SetParserStateAndEpoch);
    start.parser_event = static_cast<std::uint8_t>(SupervisorParserEvent::ParserStarting);
    start.new_epoch = 1U;
    start.parser_pid = static_cast<std::uint32_t>(::getpid());
    stamp_crc(start);
    (void)engine.on_supervisor_ctl(std::as_bytes(std::span(&start, 1)), t0);

    auto refresh_ego = [&](std::uint64_t now_ns) {
        EgoPoseUpdate ep{};
        ep.magic = kContractMagic;
        ep.version = kContractVersion;
        ep.ts_mono_ns = now_ns;
        ep.latitude_1e7 = ego_lat;
        ep.longitude_1e7 = ego_lon;
        ep.speed_cmps = ego_speed;
        ep.heading_cdeg = ego_hdg;
        stamp_crc(ep);
        (void)engine.on_ego_pose(std::as_bytes(std::span(&ep, 1)), now_ns);
    };
    refresh_ego(t0);

    std::uint32_t seq_no = 1U;
    std::uint64_t last_tick = t0;
    std::uint64_t last_hb = 0ULL;
    std::array<std::byte, 2048> rx_buf{};
    std::array<char, 2048> j_state{};
    std::array<char, 16384> j_stations{};
    std::array<char, 1024> j_metrics{};

    while (!g_stop) {
        std::array<pollfd, 2> pfds{{
            {udp_fd.get(), POLLIN, 0},
            {http_fd.get(), POLLIN, 0},
        }};
        (void)::poll(pfds.data(), pfds.size(), 20);
        const std::uint64_t now_ns = monotonic_now_ns();

        if ((pfds[0].revents & POLLIN) != 0) {
            iovec iov{rx_buf.data(), rx_buf.size()};
            msghdr msg{};
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            const ssize_t n = ::recvmsg(udp_fd.get(), &msg, 0);
            if (n > 0 && (msg.msg_flags & MSG_TRUNC) == 0) {
                const auto span = std::span<const std::byte>(
                    rx_buf.data(), static_cast<std::size_t>(n));
                const DecodeResult res = decode_udp_frame(
                    span, 1U, seq_no, now_ns, allow_fault_inject, security);
                if (res.outcome == DecodeOutcome::InjectedSigsegv) {
                    // Single-process baseline: parser crash kills the ENTIRE safety advisor!
                    trigger_controlled_sigsegv();
                } else if (res.outcome == DecodeOutcome::InjectedHang) {
                    while (!g_stop) {
                        ::pause();
                    }
                } else if (res.outcome == DecodeOutcome::DecodedCam ||
                           res.outcome == DecodeOutcome::DecodedDenm) {
                    ++seq_no;
                    (void)engine.on_ingest(std::as_bytes(std::span(&res.envelope, 1)), now_ns);
                    last_hb = now_ns;
                }
            }
        }

        if ((pfds[1].revents & POLLIN) != 0) {
            UniqueFd client(::accept(http_fd.get(), nullptr, nullptr));
            if (client.valid()) {
                timeval tv{0, 200000};
                (void)::setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                (void)::setsockopt(client.get(), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                std::array<char, 512> req{};
                (void)::recv(client.get(), req.data(), req.size() - 1U, 0);
                const std::size_t s_len = engine.format_state_json(j_state, now_ns);
                const std::size_t t_len = engine.format_stations_json(j_stations, now_ns);
                const std::size_t m_len = engine.format_metrics_json(j_metrics);
                std::string body = "{\"mode\":\"monolith-baseline\",\"state\":";
                body.append(j_state.data(), s_len > 0 ? s_len - 1U : 0U);
                body += ",\"tracked\":";
                body.append(j_stations.data(), t_len > 0 ? t_len - 1U : 0U);
                body += ",\"metrics\":";
                body.append(j_metrics.data(), m_len > 0 ? m_len - 1U : 0U);
                body += "}";
                send_http_json(client.get(), body);
            }
        }

        if (now_ns >= last_tick + 20'000'000ULL) {
            last_tick = now_ns;
            refresh_ego(now_ns);
            if (now_ns >= last_hb + 100'000'000ULL) {
                CitsEventEnvelope hb{};
                hb.magic = kContractMagic;
                hb.version = kContractVersion;
                hb.parser_epoch = 1U;
                hb.seq_no = seq_no++;
                hb.rx_mono_ns = now_ns;
                hb.kind = static_cast<std::uint8_t>(MsgKind::ParserHeartbeat);
                stamp_crc(hb);
                (void)engine.on_ingest(std::as_bytes(std::span(&hb, 1)), now_ns);
                last_hb = now_ns;
            }
            engine.on_tick_50hz(now_ns, 0ULL);
        }
    }

    return 0;
}
