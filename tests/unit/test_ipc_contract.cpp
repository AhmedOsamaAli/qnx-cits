#include <catch2/catch_test_macros.hpp>

#include "cits/crc32c.hpp"
#include "cits/fixed_containers.hpp"
#include "cits/ipc_contract.hpp"

#include <array>
#include <cstddef>
#include <cstring>

using namespace cits;
using namespace cits::ipc;

TEST_CASE("CRC-32C matches standard Castagnoli test vector 123456789", "[ipc][crc]") {
    constexpr const char* kVec = "123456789";
    std::array<std::byte, 9> bytes{};
    for (std::size_t i = 0; i < 9U; ++i) {
        bytes[i] = static_cast<std::byte>(kVec[i]);
    }
    REQUIRE(crc32c(bytes) == 0xE3069283U);
}

TEST_CASE("IPC contract structs have exact wire sizes, offsets, and CRC verification", "[ipc]") {
    REQUIRE(sizeof(CitsEventEnvelope) == 96U);
    REQUIRE(offsetof(CitsEventEnvelope, crc32c) == 92U);
    REQUIRE(sizeof(EgoPoseUpdate) == 40U);
    REQUIRE(offsetof(EgoPoseUpdate, crc32c) == 36U);
    REQUIRE(sizeof(SupervisorCtlRequest) == 40U);
    REQUIRE(offsetof(SupervisorCtlRequest, crc32c) == 36U);
    REQUIRE(sizeof(SupervisorCtlReply) == 32U);
    REQUIRE(offsetof(SupervisorCtlReply, crc32c) == 28U);

    CitsEventEnvelope env{};
    env.magic = kContractMagic;
    env.version = kContractVersion;
    env.parser_epoch = 3U;
    env.seq_no = 1U;
    env.kind = static_cast<std::uint8_t>(MsgKind::CamEvent);
    stamp_crc(env);
    REQUIRE(verify_crc(env));

    // Flipping any single bit must break CRC verification.
    env.station_id ^= 0x00010000U;
    REQUIRE_FALSE(verify_crc(env));
}

TEST_CASE("FixedJsonWriter formats integers, decimals, escapes, and detects overflow cleanly", "[containers]") {
    std::array<char, 128> buf{};
    FixedJsonWriter w(buf);
    w.ch('{');
    w.key("a"); w.i64(-42); w.ch(',');
    w.key("b"); w.fixed_decimal(-125, 10, 1); w.ch(',');
    w.key("c"); w.fixed_decimal(5, 100, 2); w.ch(',');
    w.key("s"); w.quoted("hi\"\\x");
    w.ch('}');
    w.finish_null_terminated();

    REQUIRE_FALSE(w.overflowed());
    REQUIRE(w.view() == R"({"a":-42,"b":-12.5,"c":0.05,"s":"hi\"\\x"})");

    std::array<char, 8> tiny{};
    FixedJsonWriter small(tiny);
    small.raw("0123456789");
    small.finish_null_terminated();
    REQUIRE(small.overflowed());
    REQUIRE(tiny[7] == '\0');
}
