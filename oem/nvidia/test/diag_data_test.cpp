#include "oem/nvidia/diag_data.hpp"

#include <cstdint>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;
using ::testing::HasSubstr;

namespace
{

constexpr auto receivedTime = "2026-01-02T03:04:05Z";
constexpr size_t rootPortRecordSize = 116;

void putLe(std::vector<uint8_t>& data, size_t offset, uint64_t value,
           size_t size)
{
    for (size_t i = 0; i < size; i++)
    {
        data[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

/** @brief Offset of a root port record in a PCIe telemetry payload */
size_t rootPortOffset(size_t hostBridge, size_t rootPort)
{
    return pcieTelemetryHeaderSize + hostBridge * pcieHostBridgeRecordSize +
           24 + rootPort * rootPortRecordSize;
}

std::vector<uint8_t> makePcieTelemetry(size_t hostBridges)
{
    return std::vector<uint8_t>(
        pcieTelemetryHeaderSize + hostBridges * pcieHostBridgeRecordSize, 0);
}

} // namespace

TEST(ErrorCounterPayload, decodesCounters)
{
    std::vector<uint8_t> payload(errorCounterPayloadSize, 0);
    putLe(payload, 0, 1, 4);           // cpu_corrected
    putLe(payload, 16, 0x01020304, 4); // dram_uncorrected
    putLe(payload, 24, 7, 4);          // other_soc_corrected
    putLe(payload, 540, 3, 4);         // cmet_spare_count

    auto result = parseErrorCounterPayload(payload, receivedTime);

    EXPECT_TRUE(result["data_valid"].get<bool>());
    EXPECT_EQ(receivedTime, result["event_received_timestamp"]);
    EXPECT_EQ(1, result["core_errors"]["cpu_corrected"]);
    EXPECT_EQ(0x01020304, result["core_errors"]["dram_uncorrected"]);
    EXPECT_EQ(7, result["core_errors"]["other_soc_corrected"]);
    EXPECT_EQ(3, result["cmet_spare_count"]);
    EXPECT_EQ(64, result["cmet_channels"].size());
}

TEST(ErrorCounterPayload, decodesChannelStatus)
{
    std::vector<uint8_t> payload(errorCounterPayloadSize, 0);
    /* channel 1: enabled, spare, SOCAMM module 2 */
    putLe(payload, 28 + 8 * 1, 196, 4);
    putLe(payload, 28 + 8 * 1 + 4, 0x43, 4);
    /* channel 63: disabled for exceeding the bad page threshold */
    putLe(payload, 28 + 8 * 63 + 4, 0x1c, 4);

    auto result = parseErrorCounterPayload(payload, receivedTime);
    const auto& channel1 = result["cmet_channels"][1];
    const auto& channel63 = result["cmet_channels"][63];

    EXPECT_EQ(1, channel1["channel"]);
    EXPECT_EQ(196, channel1["errors"]);
    EXPECT_EQ("0x00000043", channel1["status"]);
    EXPECT_TRUE(channel1["enabled"].get<bool>());
    EXPECT_TRUE(channel1["spare"].get<bool>());
    EXPECT_FALSE(channel1["disabled"].get<bool>());
    EXPECT_FALSE(channel1.contains("disable_reason"));
    EXPECT_EQ(2, channel1["socamm_module_index"]);

    EXPECT_TRUE(channel63["disabled"].get<bool>());
    EXPECT_EQ("threshold_of_bad_pages_exceeded", channel63["disable_reason"]);
}

TEST(ErrorCounterPayload, rejectsShortPayload)
{
    std::vector<uint8_t> payload(errorCounterPayloadSize - 1, 0);

    auto result = parseErrorCounterPayload(payload, receivedTime);

    EXPECT_FALSE(result["data_valid"].get<bool>());
    EXPECT_FALSE(result.contains("cmet_channels"));
}

TEST(PcieTelemetryPayload, decodesHeader)
{
    auto payload = makePcieTelemetry(1);
    putLe(payload, 0, 0x123456789a, 8);
    putLe(payload, 8, 0x10de, 2);
    putLe(payload, 10, 0x2f95, 2);
    putLe(payload, 14, 0x8000, 2);

    auto result = parsePcieTelemetryPayload(payload, receivedTime);

    EXPECT_TRUE(result["data_valid"].get<bool>());
    EXPECT_EQ(0x123456789a, result["timestamp_ns"]);
    EXPECT_EQ("0x10DE", result["vendor_id"]);
    EXPECT_EQ("0x2F95", result["device_id"]);
    EXPECT_EQ("0x0000", result["subsystem_id"]);
    EXPECT_EQ("0x8000", result["subsystem_vendor_id"]);
}

TEST(PcieTelemetryPayload, hostBridgeCountFollowsSize)
{
    auto payload = makePcieTelemetry(6);
    const size_t hb5 = pcieTelemetryHeaderSize + 5 * pcieHostBridgeRecordSize;
    payload[hb5] = 1;
    putLe(payload, hb5 + 4, 5, 4);
    putLe(payload, hb5 + 8, 0x100000000, 8);
    putLe(payload, hb5 + 16, 42, 8);

    auto result = parsePcieTelemetryPayload(payload, receivedTime);

    EXPECT_TRUE(result["data_valid"].get<bool>());
    EXPECT_EQ(6, result["host_bridge_count"]);
    ASSERT_EQ(6, result["host_bridges"].size());
    const auto& hb = result["host_bridges"][5];
    EXPECT_TRUE(hb["enabled"].get<bool>());
    EXPECT_EQ(5, hb["host_bridge"]);
    EXPECT_EQ(0x100000000, hb["egress_bw"]);
    EXPECT_EQ(42, hb["ingress_bw"]);
    EXPECT_EQ(8, hb["root_ports"].size());
}

TEST(PcieTelemetryPayload, decodesRootPort)
{
    auto payload = makePcieTelemetry(1);
    const size_t rp = rootPortOffset(0, 7);
    payload[rp] = 1;
    payload[rp + 1] = 7;
    putLe(payload, rp + 4, 0x0001a2b5, 4); // 0001:a2:16.5
    payload[rp + 8] = 4;                   // current width
    payload[rp + 9] = 5;                   // current speed
    payload[rp + 10] = 6;                  // max speed
    payload[rp + 11] = 16;                 // max width
    putLe(payload, rp + 12, 0x1000, 2);    // lane 0 EOM
    putLe(payload, rp + 14, 0x2000, 2);    // lane 1 EOM
    payload[rp + 44] = 4;                  // lane 0 TX preset
    payload[rp + 45] = 7;                  // lane 1 TX preset
    payload[rp + 60] = 2;                  // lanes
    putLe(payload, rp + 64, 2, 4);         // EOM status link_down
    putLe(payload, rp + 68, 9, 4);         // TX status out of range
    putLe(payload, rp + 72, 11, 4);        // ce_count
    putLe(payload, rp + 112, 13, 4);       // ur_count

    auto result = parsePcieTelemetryPayload(payload, receivedTime);
    const auto& port = result["host_bridges"][0]["root_ports"][7];

    EXPECT_TRUE(port["enabled"].get<bool>());
    EXPECT_EQ(7, port["root_port"]);
    EXPECT_EQ("0001:a2:16.5", port["sbdf"]);
    EXPECT_EQ("Gen5", port["current_link_speed"]);
    EXPECT_EQ("x4", port["current_link_width"]);
    EXPECT_EQ("Gen6", port["max_link_speed"]);
    EXPECT_EQ("x16", port["max_link_width"]);
    EXPECT_EQ(2, port["eq_values"]["num_lanes"]);
    EXPECT_EQ(nlohmann::json({0x1000, 0x2000}), port["eq_values"]["lane_eom"]);
    EXPECT_EQ(nlohmann::json({4, 7}), port["eq_values"]["lane_tx_preset"]);
    EXPECT_EQ("link_down", port["eq_values"]["eom_status"]);
    EXPECT_EQ("unknown", port["eq_values"]["tx_status"]);
    EXPECT_EQ(11, port["ce_count"]);
    EXPECT_EQ(13, port["ur_count"]);
}

TEST(PcieTelemetryPayload, namesUntrainedAndUnknownSpeeds)
{
    auto payload = makePcieTelemetry(1);
    const size_t rp = rootPortOffset(0, 0);
    payload[rp + 9] = 0;
    payload[rp + 10] = 7;

    auto result = parsePcieTelemetryPayload(payload, receivedTime);
    const auto& port = result["host_bridges"][0]["root_ports"][0];

    EXPECT_EQ("NotTrained", port["current_link_speed"]);
    EXPECT_EQ("Unknown", port["max_link_speed"]);
}

TEST(PcieTelemetryPayload, limitsLanesToRootPortWidth)
{
    auto payload = makePcieTelemetry(1);
    payload[rootPortOffset(0, 0) + 60] = 20;

    auto result = parsePcieTelemetryPayload(payload, receivedTime);
    const auto& eq = result["host_bridges"][0]["root_ports"][0]["eq_values"];

    EXPECT_EQ(20, eq["num_lanes"]);
    EXPECT_EQ(16, eq["lane_eom"].size());
    EXPECT_EQ(16, eq["lane_tx_preset"].size());
}

TEST(PcieTelemetryPayload, rejectsTrailingBytes)
{
    auto payload = makePcieTelemetry(2);
    payload.push_back(0);

    auto result = parsePcieTelemetryPayload(payload, receivedTime);

    EXPECT_FALSE(result["data_valid"].get<bool>());
    EXPECT_THAT(result["error"].get<std::string>(),
                HasSubstr("1 trailing bytes"));
    EXPECT_EQ(2, result["host_bridges"].size());
}

TEST(PcieTelemetryPayload, limitsHostBridges)
{
    auto payload = makePcieTelemetry(9);

    auto result = parsePcieTelemetryPayload(payload, receivedTime);

    EXPECT_FALSE(result["data_valid"].get<bool>());
    EXPECT_EQ(8, result["host_bridge_count"]);
    EXPECT_EQ(8, result["host_bridges"].size());
}

TEST(PcieTelemetryPayload, rejectsShortPayload)
{
    std::vector<uint8_t> payload(pcieTelemetryHeaderSize - 1, 0);

    auto result = parsePcieTelemetryPayload(payload, receivedTime);

    EXPECT_FALSE(result["data_valid"].get<bool>());
    EXPECT_TRUE(result["host_bridges"].empty());
    EXPECT_FALSE(result.contains("vendor_id"));
}

TEST(CombinedDump, completeCollection)
{
    DiagCollection collection{
        "CPU_0",
        3,
        "2026-01-02T03:04:00Z",
        "2026-01-02T03:04:09Z",
        {},
        DiagEvent{std::vector<uint8_t>(errorCounterPayloadSize, 0),
                  receivedTime},
        DiagEvent{makePcieTelemetry(1), "2026-01-02T03:04:09Z"}};

    auto dump = createCombinedDump(collection)["cpu_diagnostic_dump"];

    EXPECT_EQ("complete", dump["metadata"]["collection_status"]);
    EXPECT_EQ(2, dump["metadata"]["events_received"]);
    EXPECT_EQ("CPU_0", dump["metadata"]["device"]);
    EXPECT_EQ(3, dump["metadata"]["dump_id"]);
    EXPECT_EQ("2026-01-02T03:04:09Z", dump["metadata"]["dump_timestamp"]);
    EXPECT_FALSE(dump["metadata"].contains("missing_events"));
    EXPECT_EQ(receivedTime,
              dump["cper_error_counters"]["event_received_timestamp"]);
    EXPECT_EQ(1, dump["pcie_telemetry"]["host_bridge_count"]);
}

TEST(CombinedDump, partialCollection)
{
    DiagCollection collection{
        "CPU_0",
        3,
        "",
        "",
        {},
        std::nullopt,
        DiagEvent{makePcieTelemetry(1), receivedTime}};

    auto dump = createCombinedDump(collection)["cpu_diagnostic_dump"];

    EXPECT_EQ("partial", dump["metadata"]["collection_status"]);
    EXPECT_EQ(1, dump["metadata"]["events_received"]);
    EXPECT_EQ(nlohmann::json({"cper_error_counters"}),
              dump["metadata"]["missing_events"]);
    EXPECT_TRUE(dump["cper_error_counters"].is_null());
    EXPECT_FALSE(dump["pcie_telemetry"].is_null());
}

TEST(CombinedDump, failedCollection)
{
    DiagCollection collection{"CPU_0",      3,           "", "", {},
                              std::nullopt, std::nullopt};

    auto dump = createCombinedDump(collection)["cpu_diagnostic_dump"];

    EXPECT_EQ("failed", dump["metadata"]["collection_status"]);
    EXPECT_EQ(0, dump["metadata"]["events_received"]);
    EXPECT_EQ(nlohmann::json({"cper_error_counters", "pcie_telemetry"}),
              dump["metadata"]["missing_events"]);
}

TEST(ExecutionReport, listsTriggersAndEvents)
{
    DiagCollection collection{
        "CPU_1",
        4,
        "2026-01-02T03:04:00Z",
        "2026-01-02T03:05:30Z",
        {{2096, 0, 0x00}, {2098, 1, 0x03}},
        DiagEvent{std::vector<uint8_t>(errorCounterPayloadSize, 0),
                  receivedTime},
        std::nullopt};

    auto report = createExecutionReport(collection);

    EXPECT_EQ("Diagnostic data collection 4 for CPU_1\n"
              "Started: 2026-01-02T03:04:00Z\n"
              "Set effecter 2096 offset 0: completion code 0x00\n"
              "Set effecter 2098 offset 1: completion code 0x03\n"
              "cper_error_counters (event class 0xF0): received at "
              "2026-01-02T03:04:05Z, 544 bytes\n"
              "pcie_telemetry (event class 0xF1): not received\n"
              "Finished: 2026-01-02T03:05:30Z\n",
              report);
}

TEST(DiagDumpFileName, namedById)
{
    EXPECT_EQ("cpu_diagnostic_dump_12.json", diagDumpFileName(12));
}
