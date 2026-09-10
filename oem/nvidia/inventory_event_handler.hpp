#pragma once

#include <libpldm/base.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pldm
{
namespace oem_nvidia
{

/** @brief Extract the JSON document from an inventory event
 *
 *  The event data starts with a four byte header holding the format version,
 *  the format type and the payload size as a little endian uint16, followed by
 *  the UTF-8 JSON document.
 *
 *  @param[in] eventData - event data including the header
 *  @param[in] eventDataSize - size of the event data
 *
 *  @return the JSON document, or std::nullopt when the event is malformed
 */
std::optional<std::string_view> parseInventoryEventPayload(
    const uint8_t* eventData, size_t eventDataSize);

/**
 * @class InventoryEventHandler
 *
 * @brief Handles inventory events of processor modules
 */
class InventoryEventHandler
{
  public:
    /** @brief Check the header of one inventory event
     *
     *  @param[in] tid - TID the event came from
     *  @param[in] eventData - event data including the header
     *  @param[in] eventDataSize - size of the event data
     *
     *  @return PLDM completion code
     */
    int handleEvent(pldm_tid_t tid, const uint8_t* eventData,
                    size_t eventDataSize);
};

} // namespace oem_nvidia
} // namespace pldm
