#pragma once

#include "platform-mc/dbus_impl_fru.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pldm
{
namespace oem_nvidia
{

/** @struct ProcessorInventory
 *
 *  The processor fields of an inventory document. A field the document does
 *  not carry, or carries with a value of the wrong type or range, is empty.
 */
struct ProcessorInventory
{
    std::optional<std::string> socket;
    std::optional<std::string> family;
    std::optional<uint64_t> id;
    std::optional<uint32_t> maxSpeedInMhz;
    std::optional<uint16_t> coreCount;
    std::optional<uint16_t> threadCount;
    std::optional<std::string> manufacturer;
    std::optional<std::string> model;
    std::optional<std::string> serialNumber;
    std::optional<std::string> partNumber;
    std::optional<std::string> sku;
    std::optional<std::string> version;
};

/** @brief Parse an inventory document
 *
 *  @param[in] document - the JSON document of an inventory event
 *
 *  @return the JSON object, or std::nullopt when the document is not a JSON
 *          object
 */
std::optional<nlohmann::json> parseInventoryDocument(std::string_view document);

/** @brief Decode the processor of an inventory document
 *
 *  A processor module reports one processor, so the Processor array of the
 *  document has to hold exactly one entry.
 *
 *  @param[in] document - the parsed inventory document
 *
 *  @return the processor fields, or std::nullopt when the document does not
 *          hold exactly one processor
 */
std::optional<ProcessorInventory> decodeProcessorInventory(
    const nlohmann::json& document);

/** @brief Set the processor fields on the D-Bus object of the processor
 *
 *  The fields fill the Inventory.Item.Cpu interface of the object and its
 *  Decorator.Asset and Decorator.Revision interfaces. An empty field leaves
 *  its property unchanged.
 *
 *  @param[in] inventory - the processor fields
 *  @param[in] cpu - the Inventory.Item.Cpu interface of the object
 *  @param[in] decorators - the decorator interfaces of the object
 */
void publishProcessorInventory(const ProcessorInventory& inventory,
                               pldm::dbus_api::CpuServer& cpu,
                               pldm::dbus_api::PldmFruDecorators& decorators);

} // namespace oem_nvidia
} // namespace pldm
