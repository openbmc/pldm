#pragma once

#include "platform-mc/dbus_impl_fru.hpp"

#include <nlohmann/json.hpp>
#include <sdbusplus/bus.hpp>
#include <sdbusplus/server/object.hpp>
#include <xyz/openbmc_project/Association/Definitions/server.hpp>
#include <xyz/openbmc_project/Inventory/Item/server.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pldm
{
namespace oem_nvidia
{

/** @struct MemoryInventory
 *
 *  The fields of one memory device of an inventory document. A field the
 *  document does not carry, or carries with a value of the wrong type or
 *  range, is empty.
 */
struct MemoryInventory
{
    std::optional<uint16_t> memoryTotalWidth;
    std::optional<uint16_t> memoryDataWidth;
    std::optional<size_t> memorySizeInKB;
    std::optional<std::string> memoryDeviceLocator;
    std::optional<pldm::dbus_api::DimmServer::DeviceType> memoryType;
    std::optional<uint16_t> maxMemorySpeedInMhz;
    std::optional<uint16_t> memoryConfiguredSpeedInMhz;
    std::optional<pldm::dbus_api::DimmServer::MemoryTech> memoryMedia;
    std::optional<std::string> manufacturer;
    std::optional<std::string> model;
    std::optional<std::string> serialNumber;
    std::optional<std::string> partNumber;
    std::optional<std::string> sku;
};

/** @brief Decode the memory devices of an inventory document
 *
 *  @param[in] document - the parsed inventory document
 *
 *  @return the memory devices in the order of the Memory array, or
 *          std::nullopt when the document has no Memory array or an entry of
 *          the array is not an object
 */
std::optional<std::vector<MemoryInventory>> decodeMemoryInventory(
    const nlohmann::json& document);

/** @brief Set the memory fields on the D-Bus object of a memory device
 *
 *  The fields fill the Inventory.Item.Dimm interface of the object and its
 *  Decorator.Asset interface. An empty field leaves its property unchanged.
 *
 *  @param[in] inventory - the memory fields
 *  @param[in] dimm - the Inventory.Item.Dimm interface of the object
 *  @param[in] decorators - the decorator interfaces of the object
 */
void publishMemoryInventory(const MemoryInventory& inventory,
                            pldm::dbus_api::DimmServer& dimm,
                            pldm::dbus_api::PldmFruDecorators& decorators);

/**
 * @class MemoryObject
 *
 * The D-Bus inventory object of one memory device of a processor module. The
 * object implements xyz.openbmc_project.Inventory.Item,
 * Inventory.Item.Dimm, Decorator.Asset, and the containment association to
 * the processor of the module.
 */
class MemoryObject
{
  public:
    MemoryObject() = delete;
    MemoryObject(const MemoryObject&) = delete;
    MemoryObject& operator=(const MemoryObject&) = delete;
    MemoryObject(MemoryObject&&) = delete;
    MemoryObject& operator=(MemoryObject&&) = delete;
    ~MemoryObject() = default;

    /** @brief Constructor
     *
     *  @param[in] bus - D-Bus bus
     *  @param[in] path - D-Bus object path of the memory device
     *  @param[in] name - name of the memory device
     *  @param[in] processorPath - D-Bus object path of the processor which
     *                             contains the memory device
     *  @param[in] inventory - the memory fields
     */
    MemoryObject(sdbusplus::bus_t& bus, const std::string& path,
                 const std::string& name, const std::string& processorPath,
                 const MemoryInventory& inventory);

  private:
    using ItemIntf = sdbusplus::server::object_t<
        sdbusplus::xyz::openbmc_project::Inventory::server::Item>;
    using DimmIntf = sdbusplus::server::object_t<pldm::dbus_api::DimmServer>;
    using AssociationsIntf = sdbusplus::server::object_t<
        sdbusplus::xyz::openbmc_project::Association::server::Definitions>;

    ItemIntf item;
    DimmIntf dimm;
    pldm::dbus_api::PldmFruDecorators decorators;
    AssociationsIntf associations;
};

} // namespace oem_nvidia
} // namespace pldm
