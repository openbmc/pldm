#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pldm
{
namespace oem_nvidia
{

/** @brief Name of the report file of a collection */
constexpr auto executionReportFileName = "Execution_Report.txt";

/** @brief Size of the CPER error counters payload of event class 0xF0 */
constexpr size_t errorCounterPayloadSize = 544;

/** @brief Size of the header of the PCIe telemetry payload of event class
 *         0xF1
 */
constexpr size_t pcieTelemetryHeaderSize = 16;

/** @brief Size of the record of one host bridge in the PCIe telemetry
 *         payload
 */
constexpr size_t pcieHostBridgeRecordSize = 952;

/** @brief The payload of one diagnostic event of a collection */
struct DiagEvent
{
    /** @brief The payload without the OEM header */
    std::vector<uint8_t> payload;

    /** @brief When the event was received, as YYYY-MM-DDThh:mm:ssZ */
    std::string receivedTime;
};

/** @brief The outcome of setting one effecter offset to start a collection */
struct DiagTrigger
{
    /** @brief The effecter ID */
    uint16_t effecterId;

    /** @brief The effecter offset of the composite effecter */
    uint8_t offset;

    /** @brief The PLDM completion code of setting the effecter offset */
    int completionCode;
};

/** @brief What a collection of diagnostic data gathered */
struct DiagCollection
{
    /** @brief Name of the device the data is collected from */
    std::string device;

    /** @brief ID of the collection */
    uint32_t id;

    /** @brief When the collection started, as YYYY-MM-DDThh:mm:ssZ */
    std::string startTime;

    /** @brief When the collection ended, as YYYY-MM-DDThh:mm:ssZ */
    std::string endTime;

    /** @brief The effecter offsets set to start the collection */
    std::vector<DiagTrigger> triggers;

    /** @brief The CPER error counters, event class 0xF0 */
    std::optional<DiagEvent> errorCounters;

    /** @brief The PCIe telemetry, event class 0xF1 */
    std::optional<DiagEvent> pcieTelemetry;
};

/** @brief Decode the CPER error counters payload of event class 0xF0
 *
 *  @param[in] payload - the payload without the OEM header
 *  @param[in] receivedTime - when the event was received
 *
 *  @return the decoded counters, with data_valid false when the payload is
 *          shorter than the counters
 */
nlohmann::json parseErrorCounterPayload(std::span<const uint8_t> payload,
                                        const std::string& receivedTime);

/** @brief Decode the PCIe telemetry payload of event class 0xF1
 *
 *  The payload is a header followed by one record per host bridge, so the
 *  number of host bridges follows from the payload size.
 *
 *  @param[in] payload - the payload without the OEM header
 *  @param[in] receivedTime - when the event was received
 *
 *  @return the decoded telemetry, with data_valid false when the payload is
 *          shorter than the header, does not end on a host bridge record, or
 *          holds more host bridges than a CPU has
 */
nlohmann::json parsePcieTelemetryPayload(std::span<const uint8_t> payload,
                                         const std::string& receivedTime);

/** @brief Combine the decoded data of a collection
 *
 *  @param[in] collection - what the collection gathered
 *
 *  @return the content of the file named by diagDumpFileName()
 */
nlohmann::json createCombinedDump(const DiagCollection& collection);

/** @brief Report how a collection went
 *
 *  @param[in] collection - what the collection gathered
 *
 *  @return the content of the file named by executionReportFileName
 */
std::string createExecutionReport(const DiagCollection& collection);

/** @brief Name of the file holding the combined data of a collection
 *
 *  @param[in] id - ID of the collection
 */
std::string diagDumpFileName(uint32_t id);

} // namespace oem_nvidia
} // namespace pldm
