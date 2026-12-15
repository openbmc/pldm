#pragma once

#include "oem/nvidia/memory_inventory.hpp"
#include "oem/nvidia/processor_inventory.hpp"

#include <libpldm/base.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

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
    /** @brief Publishes the processor fields of a terminus */
    using ProcessorPublisher =
        std::function<void(pldm_tid_t, const ProcessorInventory&)>;

    /** @brief Publishes the memory devices of a terminus */
    using MemoryPublisher =
        std::function<void(pldm_tid_t, const std::vector<MemoryInventory>&)>;

    InventoryEventHandler() = delete;

    /** @brief Constructor
     *
     *  @param[in] publishProcessor - publishes the processor fields which an
     *                                inventory event of a terminus carries
     *  @param[in] publishMemory - publishes the memory devices which an
     *                             inventory event of a terminus carries
     */
    InventoryEventHandler(ProcessorPublisher publishProcessor,
                          MemoryPublisher publishMemory) :
        publishProcessor(std::move(publishProcessor)),
        publishMemory(std::move(publishMemory))
    {}

    /** @brief Decode one inventory event of a processor module and publish
     *         the processor and memory devices it reports
     *
     *  @param[in] tid - TID the event came from
     *  @param[in] eventData - event data including the header
     *  @param[in] eventDataSize - size of the event data
     *
     *  @return PLDM completion code
     */
    int handleEvent(pldm_tid_t tid, const uint8_t* eventData,
                    size_t eventDataSize);

  private:
    ProcessorPublisher publishProcessor;
    MemoryPublisher publishMemory;
};

} // namespace oem_nvidia
} // namespace pldm
