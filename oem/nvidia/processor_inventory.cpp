#include "processor_inventory.hpp"

#include <phosphor-logging/lg2.hpp>

#include <charconv>
#include <limits>
#include <system_error>

PHOSPHOR_LOG2_USING;

namespace pldm
{
namespace oem_nvidia
{

namespace
{

std::optional<std::string> getString(const nlohmann::json& object,
                                     const char* key)
{
    auto it = object.find(key);
    if (it == object.end() || !it->is_string())
    {
        return std::nullopt;
    }

    auto value = it->get<std::string>();
    if (value.empty())
    {
        return std::nullopt;
    }
    return value;
}

template <typename T>
std::optional<T> getUnsigned(const nlohmann::json& object, const char* key)
{
    auto it = object.find(key);
    if (it == object.end() || !it->is_number_unsigned())
    {
        return std::nullopt;
    }

    auto value = it->get<uint64_t>();
    if (value > std::numeric_limits<T>::max())
    {
        return std::nullopt;
    }
    return static_cast<T>(value);
}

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
    if (auto socket = getUnsigned<uint8_t>(processor, "Socket"))
    {
        inventory.socket = std::to_string(*socket);
    }
    inventory.family = getString(processor, "Family");
    if (auto id = getString(processor, "Id"))
    {
        inventory.id = parseHex(*id);
    }
    inventory.maxSpeedInMhz = getUnsigned<uint32_t>(processor, "MaxSpeedInMhz");
    inventory.coreCount = getUnsigned<uint16_t>(processor, "CoreCount");
    inventory.threadCount = getUnsigned<uint16_t>(processor, "ThreadCount");
    inventory.manufacturer = getString(processor, "Manufacturer");
    inventory.model = getString(processor, "Model");
    inventory.serialNumber = getString(processor, "SerialNumber");
    inventory.partNumber = getString(processor, "PartNumber");
    inventory.sku = getString(processor, "SKU");
    inventory.version = getString(processor, "Version");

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
