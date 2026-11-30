#include "diag_event.hpp"

#include <phosphor-logging/lg2.hpp>

PHOSPHOR_LOG2_USING;

namespace pldm
{
namespace oem_nvidia
{

std::optional<std::span<const uint8_t>> decodeDiagEventData(
    const uint8_t* eventData, size_t eventDataSize)
{
    if (!eventData || eventDataSize < diagEventHeaderSize)
    {
        return std::nullopt;
    }

    const uint8_t formatVersion = eventData[0];
    const uint8_t formatType = eventData[1];
    const size_t payloadSize = static_cast<size_t>(eventData[2]) |
                               (static_cast<size_t>(eventData[3]) << 8);

    if (formatVersion != diagEventFormatVersion ||
        formatType != diagEventFormatTypeFull ||
        eventDataSize - diagEventHeaderSize < payloadSize)
    {
        return std::nullopt;
    }

    return std::span<const uint8_t>(eventData + diagEventHeaderSize,
                                    payloadSize);
}

bool DiagEvents::startCollection(pldm_tid_t tid, DiagEventSink sink)
{
    return sinks.try_emplace(tid, std::move(sink)).second;
}

void DiagEvents::stopCollection(pldm_tid_t tid)
{
    sinks.erase(tid);
}

bool DiagEvents::isCollecting(pldm_tid_t tid) const
{
    return sinks.contains(tid);
}

int DiagEvents::handleEvent(pldm_tid_t tid, uint8_t eventClass,
                            const uint8_t* eventData, size_t eventDataSize)
{
    auto payload = decodeDiagEventData(eventData, eventDataSize);
    if (!payload)
    {
        error(
            "Terminus ID {TID}: Reject OEM event class {CLASS} of {SIZE} bytes - invalid OEM header.",
            "TID", tid, "CLASS", lg2::hex, eventClass, "SIZE", eventDataSize);
        return PLDM_ERROR_INVALID_DATA;
    }

    auto it = sinks.find(tid);
    if (it == sinks.end())
    {
        info(
            "Terminus ID {TID}: Drop OEM event class {CLASS} of {SIZE} bytes - no collection running.",
            "TID", tid, "CLASS", lg2::hex, eventClass, "SIZE", payload->size());
        return PLDM_SUCCESS;
    }

    info("Terminus ID {TID}: Received OEM event class {CLASS} of {SIZE} bytes.",
         "TID", tid, "CLASS", lg2::hex, eventClass, "SIZE", payload->size());

    /* The sink may stop the collection, so call a copy of it */
    auto sink = it->second;
    sink(eventClass, *payload);

    return PLDM_SUCCESS;
}

} // namespace oem_nvidia
} // namespace pldm
