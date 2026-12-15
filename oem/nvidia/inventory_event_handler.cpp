#include "inventory_event_handler.hpp"

#include <libpldm/base.h>

#include <phosphor-logging/lg2.hpp>

PHOSPHOR_LOG2_USING;

namespace pldm
{
namespace oem_nvidia
{

namespace
{
constexpr size_t oemHeaderSize = 4;
} // namespace

std::optional<std::string_view> parseInventoryEventPayload(
    const uint8_t* eventData, size_t eventDataSize)
{
    if (eventData == nullptr || eventDataSize < oemHeaderSize)
    {
        return std::nullopt;
    }

    size_t payloadSize = static_cast<size_t>(eventData[2]) |
                         (static_cast<size_t>(eventData[3]) << 8);
    if (payloadSize == 0 || eventDataSize - oemHeaderSize < payloadSize)
    {
        return std::nullopt;
    }

    std::string_view payload(
        reinterpret_cast<const char*>(eventData + oemHeaderSize), payloadSize);

    /* The terminus counts the NUL terminator of the document in the declared
     * size, so it has to come off before the document is passed on.
     */
    while (!payload.empty() && payload.back() == '\0')
    {
        payload.remove_suffix(1);
    }

    if (payload.empty())
    {
        return std::nullopt;
    }

    return payload;
}

int InventoryEventHandler::handleEvent(
    const pldm_tid_t tid, const uint8_t* eventData, const size_t eventDataSize)
{
    std::optional<std::string_view> payload =
        parseInventoryEventPayload(eventData, eventDataSize);
    if (!payload)
    {
        lg2::error(
            "Malformed inventory event from terminus {TID}, event size {SIZE}",
            "TID", tid, "SIZE", eventDataSize);
        return PLDM_ERROR_INVALID_DATA;
    }

    std::optional<nlohmann::json> document = parseInventoryDocument(*payload);
    if (!document)
    {
        lg2::error("Inventory event from terminus {TID} is not a JSON object",
                   "TID", tid);
        return PLDM_ERROR_INVALID_DATA;
    }

    std::optional<ProcessorInventory> processor =
        decodeProcessorInventory(*document);
    if (processor)
    {
        publishProcessor(tid, *processor);
    }
    else
    {
        lg2::error("Inventory event from terminus {TID} has no processor",
                   "TID", tid);
    }

    std::optional<std::vector<MemoryInventory>> memory =
        decodeMemoryInventory(*document);
    if (memory)
    {
        publishMemory(tid, *memory);
    }
    else
    {
        lg2::error("Inventory event from terminus {TID} has no memory array",
                   "TID", tid);
    }

    return PLDM_SUCCESS;
}

} // namespace oem_nvidia
} // namespace pldm
