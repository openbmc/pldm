#pragma once

#include <libpldm/base.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>

namespace pldm
{
namespace oem_nvidia
{

/** @brief OEM event class of the CPER error counters */
constexpr uint8_t errorCounterEventClass = 0xF0;

/** @brief OEM event class of the PCIe telemetry */
constexpr uint8_t pcieTelemetryEventClass = 0xF1;

/** @brief Size of the OEM header ahead of the payload of a diagnostic event:
 *         formatVersion (1), formatType (1), payloadSize (2, little endian)
 */
constexpr size_t diagEventHeaderSize = 4;

/** @brief The only formatVersion of the OEM header */
constexpr uint8_t diagEventFormatVersion = 0x01;

/** @brief The formatType of an OEM header followed by the full payload */
constexpr uint8_t diagEventFormatTypeFull = 0x00;

/** @brief Check the OEM header of a diagnostic event and find its payload
 *
 *  @param[in] eventData - event data of the event, starting at the OEM header
 *  @param[in] eventDataSize - size of the event data
 *
 *  @return the payload, nullopt when the event data is shorter than the
 *          header or than the payload size which the header gives, or when
 *          the header has an unknown format version or format type
 */
std::optional<std::span<const uint8_t>> decodeDiagEventData(
    const uint8_t* eventData, size_t eventDataSize);

/** @brief Receiver of the payloads of the diagnostic events of one
 *         collection
 *
 *  @param[in] eventClass - the OEM event class
 *  @param[in] payload - the payload without the OEM header, valid only
 *                       during the call
 */
using DiagEventSink =
    std::function<void(uint8_t eventClass, std::span<const uint8_t> payload)>;

/**
 * @class DiagEvents
 *
 * Hands the diagnostic events of a terminus to the collection running on the
 * terminus. The events carry no correlation token, so a terminus runs at most
 * one collection at a time.
 */
class DiagEvents
{
  public:
    /** @brief Start receiving the diagnostic events of a terminus
     *
     *  @param[in] tid - Terminus ID
     *  @param[in] sink - receiver of the payloads
     *
     *  @return false when a collection already runs on the terminus
     */
    bool startCollection(pldm_tid_t tid, DiagEventSink sink);

    /** @brief Stop receiving the diagnostic events of a terminus
     *
     *  @param[in] tid - Terminus ID
     */
    void stopCollection(pldm_tid_t tid);

    /** @brief Whether a collection runs on a terminus
     *
     *  @param[in] tid - Terminus ID
     */
    bool isCollecting(pldm_tid_t tid) const;

    /** @brief Handle one diagnostic event
     *
     *  The payload goes to the collection running on the terminus. With no
     *  collection running the event is dropped.
     *
     *  @param[in] tid - Terminus ID of the sender
     *  @param[in] eventClass - the OEM event class
     *  @param[in] eventData - event data, starting at the OEM header
     *  @param[in] eventDataSize - size of the event data
     *
     *  @return PLDM_ERROR_INVALID_DATA when the OEM header is not valid,
     *          PLDM_SUCCESS otherwise
     */
    int handleEvent(pldm_tid_t tid, uint8_t eventClass,
                    const uint8_t* eventData, size_t eventDataSize);

  private:
    /** @brief The receiver of the running collection of each terminus */
    std::map<pldm_tid_t, DiagEventSink> sinks;
};

} // namespace oem_nvidia
} // namespace pldm
