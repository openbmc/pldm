#include "oem/nvidia/memory_inventory.hpp"
#include "oem/nvidia/processor_inventory.hpp"

#include <sdbusplus/bus.hpp>
#include <sdbusplus/server/object.hpp>

#include <string_view>
#include <vector>

#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;
using pldm::dbus_api::DimmServer;
using pldm::dbus_api::PldmFruDecorators;

namespace
{

constexpr auto testPath = "/xyz/openbmc_project/inventory/system/test_dimm";

std::vector<MemoryInventory> decode(std::string_view document)
{
    auto json = parseInventoryDocument(document);
    EXPECT_TRUE(json.has_value());
    auto inventory = decodeMemoryInventory(*json);
    EXPECT_TRUE(inventory.has_value());
    return inventory.value_or(std::vector<MemoryInventory>{});
}

} // namespace

TEST(DecodeMemoryInventory, MapsMemoryFields)
{
    auto inventory = decode(R"({"Memory":[{
        "MemoryTotalWidth": 72,
        "MemoryDataWidth": 64,
        "MemorySizeKB": 134217728,
        "FormFactor": "RDIMM",
        "MemoryDeviceLocator": "LocatorA",
        "MemoryType": "LPDDR5-SDRAM",
        "MaxMemorySpeedInMHz": 8533,
        "MemoryConfiguredSpeedInMhz": 6400,
        "ECC": true,
        "MemoryMedia": "DRAM",
        "Manufacturer": "ManufacturerA",
        "Model": "ModelA",
        "SerialNumber": "SerialA",
        "PartNumber": "PartA",
        "SKU": "SkuA",
        "ProcessorModuleIndex": 1
    }]})");

    ASSERT_EQ(1U, inventory.size());
    const auto& memory = inventory.front();
    EXPECT_EQ(72, memory.memoryTotalWidth);
    EXPECT_EQ(64, memory.memoryDataWidth);
    EXPECT_EQ(134217728U, memory.memorySizeInKB);
    EXPECT_EQ("LocatorA", memory.memoryDeviceLocator);
    EXPECT_EQ(DimmServer::DeviceType::LPDDR5_SDRAM, memory.memoryType);
    EXPECT_EQ(8533, memory.maxMemorySpeedInMhz);
    EXPECT_EQ(6400, memory.memoryConfiguredSpeedInMhz);
    EXPECT_EQ(DimmServer::MemoryTech::DRAM, memory.memoryMedia);
    EXPECT_EQ("ManufacturerA", memory.manufacturer);
    EXPECT_EQ("ModelA", memory.model);
    EXPECT_EQ("SerialA", memory.serialNumber);
    EXPECT_EQ("PartA", memory.partNumber);
    EXPECT_EQ("SkuA", memory.sku);
}

TEST(DecodeMemoryInventory, KeepsOrderOfMemoryArray)
{
    auto inventory = decode(R"({"Memory":[
        {"MemoryDeviceLocator": "LocatorA"},
        {"MemoryDeviceLocator": "LocatorB"}
    ]})");

    ASSERT_EQ(2U, inventory.size());
    EXPECT_EQ("LocatorA", inventory[0].memoryDeviceLocator);
    EXPECT_EQ("LocatorB", inventory[1].memoryDeviceLocator);
}

TEST(DecodeMemoryInventory, DropsFieldsOfWrongTypeOrRange)
{
    auto inventory = decode(R"({"Memory":[{
        "MemoryTotalWidth": 65536,
        "MemoryDataWidth": -1,
        "MemoryType": "TypeA",
        "MaxMemorySpeedInMHz": "8533",
        "MemoryMedia": "MediaA",
        "Model": "",
        "Manufacturer": 7
    }]})");

    ASSERT_EQ(1U, inventory.size());
    const auto& memory = inventory.front();
    EXPECT_FALSE(memory.memoryTotalWidth.has_value());
    EXPECT_FALSE(memory.memoryDataWidth.has_value());
    EXPECT_FALSE(memory.memoryType.has_value());
    EXPECT_FALSE(memory.maxMemorySpeedInMhz.has_value());
    EXPECT_FALSE(memory.memoryMedia.has_value());
    EXPECT_FALSE(memory.model.has_value());
    EXPECT_FALSE(memory.manufacturer.has_value());
}

TEST(DecodeMemoryInventory, RejectsDocumentWithoutMemoryArray)
{
    auto none = parseInventoryDocument(R"({"Processor":[]})");
    auto notArray = parseInventoryDocument(R"({"Memory":{}})");
    auto notObject = parseInventoryDocument(R"({"Memory":[{}, 1]})");

    EXPECT_FALSE(decodeMemoryInventory(*none).has_value());
    EXPECT_FALSE(decodeMemoryInventory(*notArray).has_value());
    EXPECT_FALSE(decodeMemoryInventory(*notObject).has_value());
}

TEST(PublishMemoryInventory, SetsDimmAndAssetProperties)
{
    auto bus = sdbusplus::bus::new_default();
    sdbusplus::server::object_t<DimmServer> dimm(bus, testPath);
    PldmFruDecorators decorators(bus, testPath);

    MemoryInventory inventory{};
    inventory.memorySizeInKB = 1024;
    inventory.memoryType = DimmServer::DeviceType::LPDDR5_SDRAM;
    inventory.maxMemorySpeedInMhz = 8533;
    inventory.serialNumber = "SerialA";
    inventory.sku = "SkuA";

    publishMemoryInventory(inventory, dimm, decorators);

    EXPECT_EQ(1024U, dimm.memorySizeInKB());
    EXPECT_EQ(DimmServer::DeviceType::LPDDR5_SDRAM, dimm.memoryType());
    EXPECT_EQ(8533, dimm.maxMemorySpeedInMhz());
    ASSERT_NE(nullptr, decorators.getAsset());
    EXPECT_EQ("SerialA", decorators.getAsset()->serialNumber());
    EXPECT_EQ("SkuA", decorators.getAsset()->sku());
}

TEST(PublishMemoryInventory, AddsNoDecoratorForEmptyFields)
{
    auto bus = sdbusplus::bus::new_default();
    sdbusplus::server::object_t<DimmServer> dimm(bus, testPath);
    PldmFruDecorators decorators(bus, testPath);

    MemoryInventory inventory{};
    inventory.memoryDataWidth = 64;

    publishMemoryInventory(inventory, dimm, decorators);

    EXPECT_EQ(64, dimm.memoryDataWidth());
    EXPECT_EQ(nullptr, decorators.getAsset());
}
