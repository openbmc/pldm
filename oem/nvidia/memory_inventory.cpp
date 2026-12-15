#include "memory_inventory.hpp"

#include "inventory_json.hpp"

#include <algorithm>

namespace pldm
{
namespace oem_nvidia
{

namespace
{

using pldm::dbus_api::DimmServer;

/* The document spells the DeviceType members with a hyphen where the
 * enumeration has an underscore.
 */
std::optional<DimmServer::DeviceType> getMemoryType(
    const nlohmann::json& memory)
{
    auto value = getInventoryString(memory, "MemoryType");
    if (!value)
    {
        return std::nullopt;
    }

    std::ranges::replace(*value, '-', '_');
    return DimmServer::convertStringToDeviceType(
        "xyz.openbmc_project.Inventory.Item.Dimm.DeviceType." + *value);
}

std::optional<DimmServer::MemoryTech> getMemoryMedia(
    const nlohmann::json& memory)
{
    auto value = getInventoryString(memory, "MemoryMedia");
    if (!value)
    {
        return std::nullopt;
    }

    return DimmServer::convertStringToMemoryTech(
        "xyz.openbmc_project.Inventory.Item.Dimm.MemoryTech." + *value);
}

} // namespace

std::optional<std::vector<MemoryInventory>> decodeMemoryInventory(
    const nlohmann::json& document)
{
    auto memories = document.find("Memory");
    if (memories == document.end() || !memories->is_array())
    {
        return std::nullopt;
    }

    std::vector<MemoryInventory> inventories{};
    for (const auto& memory : *memories)
    {
        if (!memory.is_object())
        {
            return std::nullopt;
        }

        MemoryInventory inventory{};
        inventory.memoryTotalWidth =
            getInventoryUnsigned<uint16_t>(memory, "MemoryTotalWidth");
        inventory.memoryDataWidth =
            getInventoryUnsigned<uint16_t>(memory, "MemoryDataWidth");
        inventory.memorySizeInKB =
            getInventoryUnsigned<size_t>(memory, "MemorySizeKB");
        inventory.memoryDeviceLocator =
            getInventoryString(memory, "MemoryDeviceLocator");
        inventory.memoryType = getMemoryType(memory);
        inventory.maxMemorySpeedInMhz =
            getInventoryUnsigned<uint16_t>(memory, "MaxMemorySpeedInMHz");
        inventory.memoryConfiguredSpeedInMhz = getInventoryUnsigned<uint16_t>(
            memory, "MemoryConfiguredSpeedInMhz");
        inventory.memoryMedia = getMemoryMedia(memory);
        inventory.manufacturer = getInventoryString(memory, "Manufacturer");
        inventory.model = getInventoryString(memory, "Model");
        inventory.serialNumber = getInventoryString(memory, "SerialNumber");
        inventory.partNumber = getInventoryString(memory, "PartNumber");
        inventory.sku = getInventoryString(memory, "SKU");

        inventories.emplace_back(std::move(inventory));
    }

    return inventories;
}

void publishMemoryInventory(const MemoryInventory& inventory,
                            pldm::dbus_api::DimmServer& dimm,
                            pldm::dbus_api::PldmFruDecorators& decorators)
{
    if (inventory.memoryTotalWidth)
    {
        dimm.memoryTotalWidth(*inventory.memoryTotalWidth);
    }
    if (inventory.memoryDataWidth)
    {
        dimm.memoryDataWidth(*inventory.memoryDataWidth);
    }
    if (inventory.memorySizeInKB)
    {
        dimm.memorySizeInKB(*inventory.memorySizeInKB);
    }
    if (inventory.memoryDeviceLocator)
    {
        dimm.memoryDeviceLocator(*inventory.memoryDeviceLocator);
    }
    if (inventory.memoryType)
    {
        dimm.memoryType(*inventory.memoryType);
    }
    if (inventory.maxMemorySpeedInMhz)
    {
        dimm.maxMemorySpeedInMhz(*inventory.maxMemorySpeedInMhz);
    }
    if (inventory.memoryConfiguredSpeedInMhz)
    {
        dimm.memoryConfiguredSpeedInMhz(*inventory.memoryConfiguredSpeedInMhz);
    }
    if (inventory.memoryMedia)
    {
        dimm.memoryMedia(*inventory.memoryMedia);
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
}

MemoryObject::MemoryObject(sdbusplus::bus_t& bus, const std::string& path,
                           const std::string& name,
                           const std::string& processorPath,
                           const MemoryInventory& inventory) :
    item(bus, path.c_str()), dimm(bus, path.c_str()), decorators(bus, path),
    associations(bus, path.c_str())
{
    item.prettyName(name);
    item.present(true);
    associations.associations({{"contained_by", "containing", processorPath}});
    publishMemoryInventory(inventory, dimm, decorators);
}

} // namespace oem_nvidia
} // namespace pldm
