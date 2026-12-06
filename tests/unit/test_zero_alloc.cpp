#include "cits/advisor_fsm.hpp"
#include "cits/ipc_contract.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {

std::atomic<bool> g_forbid_alloc{false};
std::atomic<std::uint64_t> g_alloc_violations{0};

void record_violation(const char* kind, std::size_t bytes) noexcept {
    if (g_forbid_alloc.load(std::memory_order_relaxed)) {
        g_alloc_violations.fetch_add(1U, std::memory_order_relaxed);
        std::fprintf(stderr, "ZERO_ALLOC_VIOLATION: %s(%zu)\n", kind, bytes);
        std::abort();
    }
}

} // namespace

extern "C" {
void* __real_malloc(std::size_t size);
void* __real_calloc(std::size_t nmemb, std::size_t size);
void* __real_realloc(void* ptr, std::size_t size);

void* __wrap_malloc(std::size_t size) {
    record_violation("malloc", size);
    return __real_malloc(size);
}

void* __wrap_calloc(std::size_t nmemb, std::size_t size) {
    record_violation("calloc", nmemb * size);
    return __real_calloc(nmemb, size);
}

void* __wrap_realloc(void* ptr, std::size_t size) {
    record_violation("realloc", size);
    return __real_realloc(ptr, size);
}
} // extern "C"

void* operator new(std::size_t size) {
    record_violation("operator new", size);
    return __real_malloc(size);
}

void* operator new[](std::size_t size) {
    record_violation("operator new[]", size);
    return __real_malloc(size);
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

int main() {
    using namespace cits;
    using namespace cits::ipc;

    AdvisorEngine engine(1U);
    std::array<char, 2048> state_buf{};
    std::array<char, 8192> stations_buf{};
    std::array<char, 1024> metrics_buf{};

    // Arm both C++ operator new AND C malloc/calloc/realloc tripwires!
    g_forbid_alloc.store(true, std::memory_order_seq_cst);

    std::uint64_t now_ns = 1'000'000'000ULL;
    SupervisorCtlRequest start{};
    start.magic = kContractMagic;
    start.version = kContractVersion;
    start.op = static_cast<std::uint8_t>(SupervisorCtlOp::SetParserStateAndEpoch);
    start.parser_event = static_cast<std::uint8_t>(SupervisorParserEvent::ParserStarting);
    start.new_epoch = 1U;
    start.parser_pid = 1001U;
    stamp_crc(start);
    if (!engine.on_supervisor_ctl(std::as_bytes(std::span(&start, 1)), now_ns)) {
        return 1;
    }

    EgoPoseUpdate ego{};
    ego.magic = kContractMagic;
    ego.version = kContractVersion;
    ego.ts_mono_ns = now_ns;
    ego.latitude_1e7 = 481371540;
    ego.longitude_1e7 = 115761240;
    ego.speed_cmps = 2500;
    ego.heading_cdeg = 0;
    stamp_crc(ego);
    if (!engine.on_ego_pose(std::as_bytes(std::span(&ego, 1)), now_ns)) {
        return 2;
    }

    std::uint32_t seq = 1U;
    for (std::uint32_t tick = 0U; tick < 1000U; ++tick) {
        now_ns += 20'000'000ULL;
        engine.on_tick_50hz(now_ns, tick % 50U);

        for (std::uint32_t j = 0U; j < 10U; ++j) {
            CitsEventEnvelope env{};
            env.magic = kContractMagic;
            env.version = kContractVersion;
            env.valid_mask = kValidPosition | kValidSpeed | kValidHeading | kValidLongAccel;
            env.parser_epoch = 1U;
            env.seq_no = seq++;
            env.rx_mono_ns = now_ns;
            env.station_id = 100U + ((tick * 10U + j) % 64U);
            env.gen_delta_time_ms = static_cast<std::uint16_t>((tick * 20U + j) & 0xFFFFU);
            env.latitude_1e7 = 481377540 + static_cast<std::int32_t>(j * 1000U);
            env.longitude_1e7 = 115761240;
            env.speed_cmps = 1000;
            env.heading_cdeg = 0;
            env.long_accel_cmps2 = (j == 0U) ? -650 : 0;
            env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
            env.etsi_station_type = etsi_station::kPassengerCar;
            stamp_crc(env);
            (void)engine.on_ingest(std::as_bytes(std::span(&env, 1)), now_ns);
        }

        if (engine.format_state_json(state_buf, now_ns) == 0U ||
            engine.format_stations_json(stations_buf, now_ns) == 0U ||
            engine.format_metrics_json(metrics_buf) == 0U) {
            return 3;
        }
    }

    g_forbid_alloc.store(false, std::memory_order_seq_cst);
    std::printf("ZERO_ALLOC_PASS ticks=%llu ingests=%llu violations=%llu\n",
                static_cast<unsigned long long>(engine.metrics().tick_count),
                static_cast<unsigned long long>(engine.metrics().ingest_accepted),
                static_cast<unsigned long long>(g_alloc_violations.load()));
    return (g_alloc_violations.load() == 0ULL) ? 0 : 4;
}
