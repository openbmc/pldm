#include "processor_inventory.hpp"

#include "inventory_json.hpp"

#include <phosphor-logging/lg2.hpp>

#include <charconv>
#include <system_error>

PHOSPHOR_LOG2_USING;

namespace pldm
{
namespace oem_nvidia
{

namespace
{

std::optional<uint64_t> parseHex(std::string_view text)
{
    if (text.starts_with("0x") || text.starts_with("0X"))
    {
        text.remove_prefix(2);
    }
    if (text.empty())
    {
        return std::nullopt;
    }

    uint64_t value = 0;
    const auto* end = text.data() + text.size();
    auto [ptr, ec] = std::from_chars(text.data(), end, value, 16);
    if (ec != std::errc{} || ptr != end)
    {
        return std::nullopt;
    }
    return value;
}

} // namespace

std::optional<nlohmann::json> parseInventoryDocument(std::string_view document)
{
    auto json = nlohmann::json::parse(document, nullptr, false);
    if (json.is_discarded() || !json.is_object())
    {
        return std::nullopt;
    }
    return json;
}

std::optional<ProcessorInventory> decodeProcessorInventory(
    const nlohmann::json& document)
{
    auto processors = document.find("Processor");
    if (processors == document.end() || !processors->is_array())
    {
        return std::nullopt;
    }
    if (processors->size() != 1)
    {
        lg2::error("Inventory document holds {COUNT} processors, expected 1",
                   "COUNT", processors->size());
        return std::nullopt;
    }

    const auto& processor = processors->front();
    if (!processor.is_object())
    {
        return std::nullopt;
    }

    ProcessorInventory inventory{};
    if (auto socket = getInventoryUnsigned<uint8_t>(processor, "Socket"))
    {
        inventory.socket = std::to_string(*socket);
    }
    inventory.family = getInventoryString(processor, "Family");
    if (auto id = getInventoryString(processor, "Id"))
    {
        inventory.id = parseHex(*id);
    }
    inventory.maxSpeedInMhz =
        getInventoryUnsigned<uint32_t>(processor, "MaxSpeedInMhz");
    inventory.coreCount =
        getInventoryUnsigned<uint16_t>(processor, "CoreCount");
    inventory.threadCount =
        getInventoryUnsigned<uint16_t>(processor, "ThreadCount");
    inventory.manufacturer = getInventoryString(processor, "Manufacturer");
    inventory.model = getInventoryString(processor, "Model");
    inventory.serialNumber = getInventoryString(processor, "SerialNumber");
    inventory.partNumber = getInventoryString(processor, "PartNumber");
    inventory.sku = getInventoryString(processor, "SKU");
    inventory.version = getInventoryString(processor, "Version");

    return inventory;
}

void publishProcessorInventory(const ProcessorInventory& inventory,
                               pldm::dbus_api::CpuServer& cpu,
                               pldm::dbus_api::PldmFruDecorators& decorators)
{
    if (inventory.socket)
    {
        cpu.socket(*inventory.socket);
    }
    if (inventory.family)
    {
        cpu.family(*inventory.family);
    }
    if (inventory.id)
    {
        cpu.id(*inventory.id);
    }
    if (inventory.maxSpeedInMhz)
    {
        cpu.maxSpeedInMhz(*inventory.maxSpeedInMhz);
    }
    if (inventory.coreCount)
    {
        cpu.coreCount(*inventory.coreCount);
    }
    if (inventory.threadCount)
    {
        cpu.threadCount(*inventory.threadCount);
    }
    if (inventory.manufacturer)
    {
        decorators.manufacturer(*inventory.manufacturer);
    }
    if (inventory.model)
    {
        decorators.model(*inventory.model);
    }
    if (inventory.serialNumber)
    {
        decorators.serialNumber(*inventory.serialNumber);
    }
    if (inventory.partNumber)
    {
        decorators.partNumber(*inventory.partNumber);
    }
    if (inventory.sku)
    {
        decorators.sku(*inventory.sku);
    }
    if (inventory.version)
    {
        decorators.version(*inventory.version);
    }
}

} // namespace oem_nvidia
} // namespace pldm
