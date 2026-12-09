#include "common/test/mocked_utils.hpp"
#include "fw-update/firmware_inventory.hpp"
#include "fw-update/firmware_inventory_manager.hpp"
#include "test/test_instance_id.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace pldm;
using namespace std::chrono;
using namespace pldm::fw_update;

// Helper class for testing: inherits FirmwareInventory and exposes protected
class FirmwareInventoryTestInstance : public pldm::fw_update::FirmwareInventory
{
  public:
    using FirmwareInventory::FirmwareInventory;

    const std::string& getSoftwarePath() const
    {
        return this->softwarePath;
    }
    const SoftwareAssociationDefinitions& getAssociation() const
    {
        return this->association;
    }
    const SoftwareVersion& getVersion() const
    {
        return this->version;
    }
};

class FirmwareInventoryManagerTest : public FirmwareInventoryManager
{
  public:
    FirmwareInventoryManagerTest(const pldm::utils::DBusHandler* handler,
                                 const Configurations& config,
                                 AggregateUpdateManager& updateManager) :
        FirmwareInventoryManager(handler, config, updateManager)
    {}

    SoftwareMap& getSoftwareMap()
    {
        return softwareMap;
    }
};

TEST(GetBoardPath_WithMockHandler, ReturnsExpectedBoardPath)
{
    MockdBusHandler mockHandler;
    InventoryPath inventoryPath =
        "/xyz/openbmc_project/inventory/system/board/PLDM_Device";
    pldm::utils::GetAncestorsResponse fakeResponse = {{inventoryPath, {}}};
    EXPECT_CALL(mockHandler, getAncestors)
        .WillOnce(::testing::Return(fakeResponse));

    Configurations configurations;
    std::string boardInventoryPath =
        "/xyz/openbmc_project/inventory/system/board/PLDM_Device";
    pldm::eid endpointId = 1;
    pldm::UUID endpointUuid = "uuid";
    pldm::MctpMedium endpointMedium = "medium";
    pldm::NetworkId endpointNetId = 0;
    pldm::MctpInfoName endpointName = "BMC";
    pldm::MctpInfo endpointInfo = std::make_tuple(
        endpointId, endpointUuid, endpointMedium, endpointNetId, endpointName);
    configurations[boardInventoryPath] = endpointInfo;

    Event event(sdeventplus::Event::get_default());
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> handler(
        nullptr, event, instanceIdDb, false, seconds(1), 2, milliseconds(100));

    DescriptorMap descriptorMap{};
    ComponentInfoMap componentInfoMap{};

    AggregateUpdateManager updateManager(event, handler, instanceIdDb,
                                         descriptorMap, componentInfoMap);

    FirmwareInventoryManagerTest inventoryManager(&mockHandler, configurations,
                                                  updateManager);

    SoftwareIdentifier softwareIdentifier{endpointId, 100};
    SoftwareName softwareName{"TestDevice"};
    std::string firmwareVersion{"1.0.0"};
    base::Descriptors firmwareDescriptors;
    ComponentInfo firmwareComponentInfo;

    inventoryManager.createFirmwareEntry(
        softwareIdentifier, softwareName, firmwareVersion, firmwareDescriptors,
        firmwareComponentInfo, nullptr);
    ASSERT_TRUE(inventoryManager.getSoftwareMap().contains(softwareIdentifier));

    auto inventoryIt =
        inventoryManager.getSoftwareMap().find(softwareIdentifier);
    ASSERT_NE(inventoryIt, inventoryManager.getSoftwareMap().end());
    const auto* inventory =
        static_cast<FirmwareInventoryTestInstance*>(inventoryIt->second.get());
    ASSERT_NE(inventory, nullptr);
    EXPECT_NE(inventory->getSoftwarePath().find(
                  "/xyz/openbmc_project/software/PLDM_Device_TestDevice_"),
              std::string::npos);
    EXPECT_EQ(inventory->getVersion().version(), firmwareVersion);
}

TEST(GetBoardPath_WithMctpUsbPlatformConfig, ResolvesBoardProperty)
{
    MockdBusHandler mockHandler;
    InventoryPath platformConfigPath =
        "/xyz/openbmc_project/inventory/system/platform/Test_Platform/CPU_0";

    EXPECT_CALL(mockHandler, getAncestors(platformConfigPath, ::testing::_))
        .WillOnce(::testing::Return(pldm::utils::GetAncestorsResponse{}));
    EXPECT_CALL(mockHandler,
                getDbusPropertyVariant(
                    ::testing::StrEq(platformConfigPath),
                    ::testing::StrEq("Board"),
                    ::testing::StrEq(
                        "xyz.openbmc_project.Configuration.MCTPUSBDevice")))
        .WillOnce(::testing::Return(
            pldm::utils::PropertyValue{std::string("Test Board 0")}));
    EXPECT_CALL(mockHandler,
                getSubTreePaths("/xyz/openbmc_project/inventory/system", 0,
                                ::testing::_))
        .WillOnce(::testing::Return(pldm::utils::GetSubTreePathsResponse{
            "/xyz/openbmc_project/inventory/system/board/Other_Board",
            "/xyz/openbmc_project/inventory/system/board/Test_Board_0"}));

    auto boardPath = getBoardPath(mockHandler, platformConfigPath);
    ASSERT_TRUE(boardPath.has_value());
    EXPECT_EQ(*boardPath,
              "/xyz/openbmc_project/inventory/system/board/Test_Board_0");
}

TEST(GetBoardPath_WithMctpUsbPlatformConfig, ReturnsNulloptWhenBoardNotFound)
{
    MockdBusHandler mockHandler;
    InventoryPath platformConfigPath =
        "/xyz/openbmc_project/inventory/system/platform/Test_Platform/CPU_0";

    EXPECT_CALL(mockHandler, getAncestors(platformConfigPath, ::testing::_))
        .WillOnce(::testing::Return(pldm::utils::GetAncestorsResponse{}));
    EXPECT_CALL(mockHandler,
                getDbusPropertyVariant(
                    ::testing::StrEq(platformConfigPath),
                    ::testing::StrEq("Board"),
                    ::testing::StrEq(
                        "xyz.openbmc_project.Configuration.MCTPUSBDevice")))
        .WillOnce(::testing::Return(
            pldm::utils::PropertyValue{std::string("Missing_Board")}));
    EXPECT_CALL(mockHandler,
                getSubTreePaths("/xyz/openbmc_project/inventory/system", 0,
                                ::testing::_))
        .WillOnce(::testing::Return(pldm::utils::GetSubTreePathsResponse{
            "/xyz/openbmc_project/inventory/system/board/Other_Board"}));

    auto boardPath = getBoardPath(mockHandler, platformConfigPath);
    EXPECT_FALSE(boardPath.has_value());
}

TEST(GetBoardPath_WithMctpUsbPlatformConfig,
     CreateFirmwareEntryUsesResolvedBoardName)
{
    MockdBusHandler mockHandler;
    InventoryPath platformConfigPath =
        "/xyz/openbmc_project/inventory/system/platform/Test_Platform/CPU_0";

    EXPECT_CALL(mockHandler, getAncestors(platformConfigPath, ::testing::_))
        .WillOnce(::testing::Return(pldm::utils::GetAncestorsResponse{}));
    EXPECT_CALL(mockHandler,
                getDbusPropertyVariant(
                    ::testing::StrEq(platformConfigPath),
                    ::testing::StrEq("Board"),
                    ::testing::StrEq(
                        "xyz.openbmc_project.Configuration.MCTPUSBDevice")))
        .WillOnce(::testing::Return(
            pldm::utils::PropertyValue{std::string("Test_Board_0")}));
    EXPECT_CALL(mockHandler,
                getSubTreePaths("/xyz/openbmc_project/inventory/system", 0,
                                ::testing::_))
        .WillOnce(::testing::Return(pldm::utils::GetSubTreePathsResponse{
            "/xyz/openbmc_project/inventory/system/board/Test_Board_0"}));

    Configurations configurations;
    pldm::eid endpointId = 16;
    pldm::UUID endpointUuid = "uuid";
    pldm::MctpMedium endpointMedium = "medium";
    pldm::NetworkId endpointNetId = 1;
    pldm::MctpInfoName endpointName = "CPU_0";
    configurations[platformConfigPath] = std::make_tuple(
        endpointId, endpointUuid, endpointMedium, endpointNetId, endpointName);

    Event event(sdeventplus::Event::get_default());
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> handler(
        nullptr, event, instanceIdDb, false, seconds(1), 2, milliseconds(100));

    DescriptorMap descriptorMap{};
    ComponentInfoMap componentInfoMap{};

    AggregateUpdateManager updateManager(event, handler, instanceIdDb,
                                         descriptorMap, componentInfoMap);

    FirmwareInventoryManagerTest inventoryManager(&mockHandler, configurations,
                                                  updateManager);

    SoftwareIdentifier softwareIdentifier{endpointId, 100};
    SoftwareName softwareName{"CPU_0"};
    std::string firmwareVersion{"1.0.0"};
    base::Descriptors firmwareDescriptors;
    ComponentInfo firmwareComponentInfo;

    inventoryManager.createFirmwareEntry(
        softwareIdentifier, softwareName, firmwareVersion, firmwareDescriptors,
        firmwareComponentInfo, nullptr);

    auto inventoryIt =
        inventoryManager.getSoftwareMap().find(softwareIdentifier);
    ASSERT_NE(inventoryIt, inventoryManager.getSoftwareMap().end());
    const auto* inventory =
        static_cast<FirmwareInventoryTestInstance*>(inventoryIt->second.get());
    ASSERT_NE(inventory, nullptr);
    EXPECT_NE(inventory->getSoftwarePath().find(
                  "/xyz/openbmc_project/software/Test_Board_0_CPU_0_"),
              std::string::npos);
    EXPECT_EQ(inventory->getVersion().version(), firmwareVersion);
}
