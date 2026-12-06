#include "cits/advisor_fsm.hpp"
#include "cits/ipc_contract.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

int main(int argc, char** argv) {
    using namespace cits;
    using namespace cits::ipc;

    std::uint64_t iterations = 100000ULL;
    if (argc > 1) {
        const long long parsed = std::atoll(argv[1]);
        if (parsed > 0) {
            iterations = static_cast<std::uint64_t>(parsed);
        }
    }

    std::mt19937_64 rng(0xC175F022ULL);
    AdvisorEngine engine(1U);
    std::uint64_t now_ns = 10'000'000'000ULL;

    SupervisorCtlRequest start{};
    start.magic = kContractMagic;
    start.version = kContractVersion;
    start.op = static_cast<std::uint8_t>(SupervisorCtlOp::SetParserStateAndEpoch);
    start.parser_event = static_cast<std::uint8_t>(SupervisorParserEvent::ParserStarting);
    start.new_epoch = 1U;
    start.parser_pid = 42U;
    stamp_crc(start);
    (void)engine.on_supervisor_ctl(std::as_bytes(std::span(&start, 1)), now_ns);

    std::array<std::byte, 160> buf{};
    std::array<char, 2048> json_buf{};
    std::uint64_t accepted = 0ULL;
    std::uint64_t rejected = 0ULL;

    for (std::uint64_t i = 0ULL; i < iterations; ++i) {
        if ((i & 7ULL) == 0ULL) {
            now_ns += 20'000'000ULL;
            engine.on_tick_50hz(now_ns, 0ULL);
        }

        const std::uint64_t mode = rng() % 5ULL;
        if (mode == 0ULL) {
            // Pure random bytes and random length (tests truncated & oversized IPC frames).
            const std::size_t len = static_cast<std::size_t>(rng() % buf.size());
            for (std::size_t k = 0U; k < len; ++k) {
                buf[k] = static_cast<std::byte>(rng() & 0xFFU);
            }
            const auto r = engine.on_ingest(std::span<const std::byte>(buf.data(), len), now_ns);
            r ? ++accepted : ++rejected;
        } else if (mode == 1ULL) {
            // Structurally plausible envelope with valid CRC but fuzzed fields/bounds/sentinels.
            CitsEventEnvelope env{};
            for (std::size_t k = 0U; k < sizeof(env); ++k) {
                buf[k] = static_cast<std::byte>(rng() & 0xFFU);
            }
            std::memcpy(&env, buf.data(), sizeof(env));
            env.magic = kContractMagic;
            env.version = kContractVersion;
            env.parser_epoch = 1U;
            env.rx_mono_ns = now_ns - (rng() % 1'000'000'000ULL);
            std::memset(env.reserved, 0, sizeof(env.reserved));
            stamp_crc(env);
            const auto r = engine.on_ingest(std::as_bytes(std::span(&env, 1)), now_ns);
            r ? ++accepted : ++rejected;
        } else if (mode == 2ULL) {
            // Mutated EgoPoseUpdate.
            const std::size_t len = static_cast<std::size_t>(rng() % 64U);
            for (std::size_t k = 0U; k < len; ++k) {
                buf[k] = static_cast<std::byte>(rng() & 0xFFU);
            }
            (void)engine.on_ego_pose(std::span<const std::byte>(buf.data(), len), now_ns);
        } else if (mode == 3ULL) {
            // Mutated SupervisorCtlRequest.
            const std::size_t len = static_cast<std::size_t>(rng() % 64U);
            for (std::size_t k = 0U; k < len; ++k) {
                buf[k] = static_cast<std::byte>(rng() & 0xFFU);
            }
            (void)engine.on_supervisor_ctl(std::span<const std::byte>(buf.data(), len), now_ns);
        } else {
            // Valid CRC envelope with 1-bit flip (guarantees CRC catches bit flips).
            CitsEventEnvelope env{};
            env.magic = kContractMagic;
            env.version = kContractVersion;
            env.valid_mask = kValidPosition;
            env.parser_epoch = 1U;
            env.seq_no = static_cast<std::uint32_t>(i + 1U);
            env.rx_mono_ns = now_ns;
            env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
            stamp_crc(env);
            std::memcpy(buf.data(), &env, sizeof(env));
            const std::size_t bit_byte = static_cast<std::size_t>(rng() % sizeof(env));
            buf[bit_byte] ^= static_cast<std::byte>(1U << (rng() % 8U));
            const auto r = engine.on_ingest(std::span<const std::byte>(buf.data(), sizeof(env)), now_ns);
            if (r.has_value()) {
                std::fprintf(stderr, "FUZZ_ERROR: bit-flipped envelope accepted!\n");
                return 2;
            }
            ++rejected;
        }

        if ((i & 1023ULL) == 0ULL) {
            (void)engine.format_state_json(json_buf, now_ns);
        }
    }

    std::printf("FUZZ_PASS iterations=%llu accepted=%llu rejected=%llu\n",
                static_cast<unsigned long long>(iterations),
                static_cast<unsigned long long>(accepted),
                static_cast<unsigned long long>(rejected));
    return 0;
}
