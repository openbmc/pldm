#include "oem/nvidia/processor_inventory.hpp"

#include <sdbusplus/bus.hpp>

#include <string>
#include <string_view>

#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;
using pldm::dbus_api::CpuServer;
using pldm::dbus_api::PldmEntityReq;
using pldm::dbus_api::PldmFruDecorators;

namespace
{

constexpr auto testPath = "/xyz/openbmc_project/inventory/system/test_cpu";

ProcessorInventory decode(std::string_view document)
{
    auto json = parseInventoryDocument(document);
    EXPECT_TRUE(json.has_value());
    auto inventory = decodeProcessorInventory(*json);
    EXPECT_TRUE(inventory.has_value());
    return inventory.value_or(ProcessorInventory{});
}

} // namespace

TEST(ParseInventoryDocument, RejectsDocumentWhichIsNotAnObject)
{
    EXPECT_FALSE(parseInventoryDocument(R"({"Processor":)").has_value());
    EXPECT_FALSE(parseInventoryDocument(R"([1, 2])").has_value());
}

TEST(DecodeProcessorInventory, MapsProcessorFields)
{
    auto inventory = decode(R"({"Processor":[{
        "Socket": 1,
        "Family": "FamilyA",
        "Id": "0x036b0410",
        "MaxSpeedInMhz": 3000,
        "CoreCount": 88,
        "ThreadCount": 176,
        "Manufacturer": "ManufacturerA",
        "Model": "ModelA",
        "ModelRevision": "A01",
        "SerialNumber": "SerialA",
        "PartNumber": "PartA",
        "SKU": "SkuA",
        "Version": "VersionA"
    }]})");

    EXPECT_EQ("1", inventory.socket);
    EXPECT_EQ("FamilyA", inventory.family);
    EXPECT_EQ(0x036b0410U, inventory.id);
    EXPECT_EQ(3000U, inventory.maxSpeedInMhz);
    EXPECT_EQ(88, inventory.coreCount);
    EXPECT_EQ(176, inventory.threadCount);
    EXPECT_EQ("ManufacturerA", inventory.manufacturer);
    EXPECT_EQ("ModelA", inventory.model);
    EXPECT_EQ("SerialA", inventory.serialNumber);
    EXPECT_EQ("PartA", inventory.partNumber);
    EXPECT_EQ("SkuA", inventory.sku);
    EXPECT_EQ("VersionA", inventory.version);
}

TEST(DecodeProcessorInventory, ParsesIdWithoutPrefix)
{
    EXPECT_EQ(0xabcdU, decode(R"({"Processor":[{"Id":"abcd"}]})").id);
}

TEST(DecodeProcessorInventory, DropsFieldsOfWrongTypeOrRange)
{
    auto inventory = decode(R"({"Processor":[{
        "Socket": 256,
        "Id": "0xzz",
        "CoreCount": 65536,
        "ThreadCount": -1,
        "Model": "",
        "Manufacturer": 7
    }]})");

    EXPECT_FALSE(inventory.socket.has_value());
    EXPECT_FALSE(inventory.id.has_value());
    EXPECT_FALSE(inventory.coreCount.has_value());
    EXPECT_FALSE(inventory.threadCount.has_value());
    EXPECT_FALSE(inventory.model.has_value());
    EXPECT_FALSE(inventory.manufacturer.has_value());
}

TEST(DecodeProcessorInventory, RejectsDocumentWithoutOneProcessor)
{
    auto none = parseInventoryDocument(R"({"Memory":[]})");
    auto empty = parseInventoryDocument(R"({"Processor":[]})");
    auto two = parseInventoryDocument(
        R"({"Processor":[{"CoreCount":1},{"CoreCount":2}]})");

    EXPECT_FALSE(decodeProcessorInventory(*none).has_value());
    EXPECT_FALSE(decodeProcessorInventory(*empty).has_value());
    EXPECT_FALSE(decodeProcessorInventory(*two).has_value());
}

TEST(PublishProcessorInventory, SetsCpuAndDecoratorProperties)
{
    auto bus = sdbusplus::bus::new_default();
    PldmEntityReq<CpuServer> cpu(bus, testPath);
    PldmFruDecorators decorators(bus, testPath);

    ProcessorInventory inventory{};
    inventory.socket = "1";
    inventory.id = 0x1f;
    inventory.coreCount = 88;
    inventory.serialNumber = "SerialA";
    inventory.version = "VersionA";

    publishProcessorInventory(inventory, cpu, decorators);

    EXPECT_EQ("1", cpu.socket());
    EXPECT_EQ(0x1fU, cpu.id());
    EXPECT_EQ(88, cpu.coreCount());
    ASSERT_NE(nullptr, decorators.getAsset());
    EXPECT_EQ("SerialA", decorators.getAsset()->serialNumber());
    ASSERT_NE(nullptr, decorators.getRevision());
    EXPECT_EQ("VersionA", decorators.getRevision()->version());
}

TEST(PublishProcessorInventory, AddsNoDecoratorForEmptyFields)
{
    auto bus = sdbusplus::bus::new_default();
    PldmEntityReq<CpuServer> cpu(bus, testPath);
    PldmFruDecorators decorators(bus, testPath);

    ProcessorInventory inventory{};
    inventory.coreCount = 88;

    publishProcessorInventory(inventory, cpu, decorators);

    EXPECT_EQ(88, cpu.coreCount());
    EXPECT_EQ(nullptr, decorators.getAsset());
    EXPECT_EQ(nullptr, decorators.getRevision());
}
