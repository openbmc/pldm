#include "diag_data.hpp"

#include "diag_event.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <map>

namespace pldm
{
namespace oem_nvidia
{

namespace
{

using json = nlohmann::json;

constexpr size_t cmetChannelCount = 64;
constexpr size_t maxHostBridges = 8;
constexpr size_t rootPortsPerHostBridge = 8;
constexpr size_t maxLanesPerRootPort = 16;

/* Offsets in the CPER error counters payload */
constexpr size_t cmetInfoOffset = 28;
constexpr size_t cmetInfoSize = 8;
constexpr size_t cmetSpareCountOffset =
    cmetInfoOffset + cmetChannelCount * cmetInfoSize;

/* Offsets in a host bridge record */
constexpr size_t hbEnabledOffset = 0;
constexpr size_t hbNumOffset = 4;
constexpr size_t hbEgressBwOffset = 8;
constexpr size_t hbIngressBwOffset = 16;
constexpr size_t hbRootPortsOffset = 24;
constexpr size_t rootPortRecordSize = 116;

/* Offsets in a root port record */
constexpr size_t rpEnabledOffset = 0;
constexpr size_t rpNumOffset = 1;
constexpr size_t rpSbdfOffset = 4;
constexpr size_t rpLinkWidthOffset = 8;
constexpr size_t rpLinkSpeedOffset = 9;
constexpr size_t rpMaxLinkSpeedOffset = 10;
constexpr size_t rpMaxLinkWidthOffset = 11;
constexpr size_t rpLaneEomOffset = 12;
constexpr size_t rpLaneTxPresetOffset = 44;
constexpr size_t rpNumLanesOffset = 60;
constexpr size_t rpEomStatusOffset = 64;
constexpr size_t rpTxStatusOffset = 68;
constexpr size_t rpCountersOffset = 72;

static_assert(cmetSpareCountOffset + 4 == errorCounterPayloadSize);
static_assert(hbRootPortsOffset + rootPortsPerHostBridge * rootPortRecordSize ==
              pcieHostBridgeRecordSize);
static_assert(rpCountersOffset + 11 * 4 == rootPortRecordSize);

/** @brief Read a little-endian integer, the caller checks the bounds */
template <typename T>
T readLe(std::span<const uint8_t> data, size_t offset)
{
    T value = 0;
    for (size_t i = 0; i < sizeof(T); i++)
    {
        value |= static_cast<T>(data[offset + i]) << (8 * i);
    }
    return value;
}

std::string getLinkSpeedName(uint8_t speed)
{
    if (speed == 0)
    {
        return "NotTrained";
    }
    if (speed <= 6)
    {
        return std::format("Gen{}", speed);
    }
    return "Unknown";
}

std::string formatSbdf(uint32_t sbdf)
{
    return std::format("{:04x}:{:02x}:{:02x}.{}", (sbdf >> 16) & 0xffff,
                       (sbdf >> 8) & 0xff, (sbdf >> 3) & 0x1f, sbdf & 0x07);
}

std::string getEqStatusName(uint32_t status)
{
    static constexpr std::array<const char*, 4> names = {
        "valid", "speed_too_low", "link_down", "mnoc_fail"};

    return status < names.size() ? names[status] : "unknown";
}

json parseRootPort(std::span<const uint8_t> rp)
{
    json result;
    result["enabled"] = rp[rpEnabledOffset] != 0;
    result["root_port"] = rp[rpNumOffset];
    result["sbdf"] = formatSbdf(readLe<uint32_t>(rp, rpSbdfOffset));
    result["current_link_speed"] = getLinkSpeedName(rp[rpLinkSpeedOffset]);
    result["current_link_width"] = std::format("x{}", rp[rpLinkWidthOffset]);
    result["max_link_speed"] = getLinkSpeedName(rp[rpMaxLinkSpeedOffset]);
    result["max_link_width"] = std::format("x{}", rp[rpMaxLinkWidthOffset]);

    const uint8_t numLanes = rp[rpNumLanesOffset];
    const size_t lanes = std::min<size_t>(numLanes, maxLanesPerRootPort);
    json laneEom = json::array();
    json laneTxPreset = json::array();
    for (size_t lane = 0; lane < lanes; lane++)
    {
        laneEom.push_back(readLe<uint16_t>(rp, rpLaneEomOffset + lane * 2));
        laneTxPreset.push_back(rp[rpLaneTxPresetOffset + lane]);
    }

    json eq;
    eq["num_lanes"] = numLanes;
    eq["lane_eom"] = laneEom;
    eq["lane_tx_preset"] = laneTxPreset;
    eq["eom_status"] = getEqStatusName(readLe<uint32_t>(rp, rpEomStatusOffset));
    eq["tx_status"] = getEqStatusName(readLe<uint32_t>(rp, rpTxStatusOffset));
    result["eq_values"] = eq;

    static constexpr std::array<const char*, 11> counters = {
        "ce_count",
        "ue_fatal_count",
        "ue_fatal_dlp_count",
        "ue_fatal_sde_count",
        "ue_fatal_fcp_count",
        "ue_fatal_rcvr_ovfl_count",
        "ue_fatal_malf_tlp_count",
        "ue_fatal_uie_count",
        "ue_fatal_ide_count",
        "ue_nonfatal_count",
        "ur_count"};
    for (size_t i = 0; i < counters.size(); i++)
    {
        result[counters[i]] = readLe<uint32_t>(rp, rpCountersOffset + i * 4);
    }

    return result;
}

json parseHostBridge(std::span<const uint8_t> hb)
{
    json result;
    result["enabled"] = hb[hbEnabledOffset] != 0;
    result["host_bridge"] = readLe<uint32_t>(hb, hbNumOffset);
    result["egress_bw"] = readLe<uint64_t>(hb, hbEgressBwOffset);
    result["ingress_bw"] = readLe<uint64_t>(hb, hbIngressBwOffset);

    json rootPorts = json::array();
    for (size_t r = 0; r < rootPortsPerHostBridge; r++)
    {
        rootPorts.push_back(parseRootPort(hb.subspan(
            hbRootPortsOffset + r * rootPortRecordSize, rootPortRecordSize)));
    }
    result["root_ports"] = rootPorts;

    return result;
}

} // namespace

json parseErrorCounterPayload(std::span<const uint8_t> payload,
                              const std::string& receivedTime)
{
    json result;

    if (payload.size() < errorCounterPayloadSize)
    {
        result["error"] = "Payload too small";
        result["data_valid"] = false;
        return result;
    }

    result["event_received_timestamp"] = receivedTime;
    result["data_valid"] = true;

    static constexpr std::array<const char*, 7> coreErrorNames = {
        "cpu_corrected",      "uncore_corrected", "cache_corrected",
        "dram_corrected",     "dram_uncorrected", "pages_retired",
        "other_soc_corrected"};
    json coreErrors;
    for (size_t i = 0; i < coreErrorNames.size(); i++)
    {
        coreErrors[coreErrorNames[i]] = readLe<uint32_t>(payload, i * 4);
    }
    result["core_errors"] = coreErrors;

    static constexpr std::array<const char*, 4> disableReasons = {
        "alias_checker", "training_at_por_frequency_failed",
        "training_at_boot_frequency_failed", "threshold_of_bad_pages_exceeded"};

    json cmetChannels = json::array();
    for (size_t i = 0; i < cmetChannelCount; i++)
    {
        const size_t offset = cmetInfoOffset + i * cmetInfoSize;
        const auto status = readLe<uint32_t>(payload, offset + 4);
        const bool disabled = (status & 0x04) != 0;

        json channel;
        channel["channel"] = i;
        channel["errors"] = readLe<uint32_t>(payload, offset);
        channel["status"] = std::format("0x{:08X}", status);
        channel["enabled"] = (status & 0x01) != 0;
        channel["spare"] = (status & 0x02) != 0;
        channel["disabled"] = disabled;
        if (disabled)
        {
            channel["disable_reason"] = disableReasons[(status >> 3) & 0x03];
        }
        channel["socamm_module_index"] = (status >> 5) & 0x07;
        cmetChannels.push_back(channel);
    }
    result["cmet_channels"] = cmetChannels;
    result["cmet_spare_count"] =
        readLe<uint32_t>(payload, cmetSpareCountOffset);

    return result;
}

json parsePcieTelemetryPayload(std::span<const uint8_t> payload,
                               const std::string& receivedTime)
{
    json result;
    result["event_received_timestamp"] = receivedTime;
    result["data_valid"] = true;

    if (payload.size() < pcieTelemetryHeaderSize)
    {
        result["data_valid"] = false;
        result["host_bridges"] = json::array();
        return result;
    }

    result["timestamp_ns"] = readLe<uint64_t>(payload, 0);
    result["vendor_id"] = std::format("0x{:04X}", readLe<uint16_t>(payload, 8));
    result["device_id"] =
        std::format("0x{:04X}", readLe<uint16_t>(payload, 10));
    result["subsystem_id"] =
        std::format("0x{:04X}", readLe<uint16_t>(payload, 12));
    result["subsystem_vendor_id"] =
        std::format("0x{:04X}", readLe<uint16_t>(payload, 14));

    const size_t hbBytes = payload.size() - pcieTelemetryHeaderSize;
    const size_t hbRecords = hbBytes / pcieHostBridgeRecordSize;
    const size_t hbCount = std::min(hbRecords, maxHostBridges);
    if (hbBytes % pcieHostBridgeRecordSize != 0)
    {
        result["data_valid"] = false;
        result["error"] = std::format(
            "Unexpected PCIe telemetry payload size {} ({} trailing bytes "
            "after {} host bridge records of {} bytes)",
            payload.size(), hbBytes % pcieHostBridgeRecordSize, hbRecords,
            pcieHostBridgeRecordSize);
    }
    else if (hbRecords > maxHostBridges)
    {
        result["data_valid"] = false;
        result["error"] = std::format(
            "PCIe telemetry payload carries {} host bridge records, more "
            "than {}; only the first {} are reported",
            hbRecords, maxHostBridges, hbCount);
    }
    result["host_bridge_count"] = hbCount;

    json hostBridges = json::array();
    for (size_t h = 0; h < hbCount; h++)
    {
        hostBridges.push_back(parseHostBridge(payload.subspan(
            pcieTelemetryHeaderSize + h * pcieHostBridgeRecordSize,
            pcieHostBridgeRecordSize)));
    }
    result["host_bridges"] = hostBridges;

    return result;
}

json createCombinedDump(const DiagCollection& collection)
{
    std::vector<std::string> missingEvents;
    if (!collection.errorCounters)
    {
        missingEvents.emplace_back("cper_error_counters");
    }
    if (!collection.pcieTelemetry)
    {
        missingEvents.emplace_back("pcie_telemetry");
    }

    json metadata;
    metadata["dump_timestamp"] = collection.endTime;
    metadata["device"] = collection.device;
    metadata["dump_id"] = collection.id;
    metadata["events_expected"] = 2;
    metadata["events_received"] = 2 - missingEvents.size();
    if (missingEvents.empty())
    {
        metadata["collection_status"] = "complete";
    }
    else
    {
        metadata["collection_status"] =
            missingEvents.size() == 2 ? "failed" : "partial";
        metadata["missing_events"] = missingEvents;
    }

    json dump;
    dump["metadata"] = metadata;
    dump["cper_error_counters"] =
        collection.errorCounters
            ? parseErrorCounterPayload(collection.errorCounters->payload,
                                       collection.errorCounters->receivedTime)
            : json(nullptr);
    dump["pcie_telemetry"] =
        collection.pcieTelemetry
            ? parsePcieTelemetryPayload(collection.pcieTelemetry->payload,
                                        collection.pcieTelemetry->receivedTime)
            : json(nullptr);

    json root;
    root["cpu_diagnostic_dump"] = dump;
    return root;
}

std::string createExecutionReport(const DiagCollection& collection)
{
    std::string report =
        std::format("Diagnostic data collection {} for {}\nStarted: {}\n",
                    collection.id, collection.device, collection.startTime);

    for (const auto& trigger : collection.triggers)
    {
        report += std::format(
            "Set effecter {} offset {}: completion code 0x{:02x}\n",
            trigger.effecterId, trigger.offset, trigger.completionCode);
    }

    auto reportEvent = [&report](const char* name, uint8_t eventClass,
                                 const std::optional<DiagEvent>& event) {
        if (event)
        {
            report += std::format(
                "{} (event class 0x{:02X}): received at {}, {} bytes\n", name,
                eventClass, event->receivedTime, event->payload.size());
        }
        else
        {
            report += std::format("{} (event class 0x{:02X}): not received\n",
                                  name, eventClass);
        }
    };
    reportEvent("cper_error_counters", errorCounterEventClass,
                collection.errorCounters);
    reportEvent("pcie_telemetry", pcieTelemetryEventClass,
                collection.pcieTelemetry);

    report += std::format("Finished: {}\n", collection.endTime);

    return report;
}

std::string diagDumpFileName(uint32_t id)
{
    return std::format("cpu_diagnostic_dump_{}.json", id);
}

} // namespace oem_nvidia
} // namespace pldm
