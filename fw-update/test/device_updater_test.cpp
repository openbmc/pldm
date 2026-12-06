#include "fw-update/device_updater.hpp"
#include "fw-update/package_parser.hpp"
#include "fw-update/update_manager.hpp"
#include "requester/handler.hpp"
#include "test/test_instance_id.hpp"

#include <libpldm/firmware_update.h>

#include <chrono>
#include <fstream>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace pldm;
using namespace pldm::fw_update;

/** @brief Minimal UpdateManagerBase for tests without D-Bus */
class TestUpdateManager : public UpdateManagerBase
{
  public:
    using UpdateManagerBase::UpdateManagerBase;

    MOCK_METHOD(void, updateDeviceCompletion, (mctp_eid_t, bool), (override));
    void updateActivationProgress() override {}
    void activatePackage() override {}
    void resetActivationState() override {}
};

class DeviceUpdaterTest : public testing::Test
{
  protected:
    DeviceUpdaterTest() :
        package("./test_pkg", std::ios::binary | std::ios::in | std::ios::ate)
    {
        fwDeviceIDRecord = {
            1,
            {0x00},
            "VersionString2",
            {{PLDM_FWUP_UUID,
              std::vector<uint8_t>{0x16, 0x20, 0x23, 0xC9, 0x3E, 0xC5, 0x41,
                                   0x15, 0x95, 0xF4, 0x48, 0x70, 0x1D, 0x49,
                                   0xD6, 0x75}}},
            {}};
        compImageInfos = {
            {10, 100, 0xFFFFFFFF, 0, 0, 139, 1024, "VersionString3"}};
        compInfo = {{std::make_pair(10, 100), 1}};
    }

    // Response handler the requester keeps for a request of the updater
    static auto outstandingResponse(DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.guarded(&DeviceUpdater::requestUpdate);
    }

    static auto outstandingCheckedResponse(DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.guarded(&DeviceUpdater::passCompTable);
    }

    static auto outstandingCancelComponentResponse(DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.guarded(&DeviceUpdater::cancelUpdateComponent);
    }

    static size_t componentIndexOf(const DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.componentIndex;
    }

    static void sendUpdateComponent(DeviceUpdater& deviceUpdater)
    {
        deviceUpdater.sendUpdateComponentRequest(0);
    }

    static bool completionTimerRunning(const DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.completionTimer &&
               deviceUpdater.completionTimer->isRunning();
    }

    static bool fwDataTimerRunning(const DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.reqFwDataTimer &&
               deviceUpdater.reqFwDataTimer->isRunning();
    }

    static std::chrono::seconds fwDataTimeoutOf(
        const DeviceUpdater& deviceUpdater)
    {
        return deviceUpdater.reqFwDataTimeout;
    }

    static void reqFwDataTimedOut(DeviceUpdater& deviceUpdater)
    {
        deviceUpdater.reqFwDataTimedOut();
    }

    // UpdateComponent response: the component can be updated, and the device
    // needs timeBeforeReqFwData seconds before its first RequestFirmwareData
    static bool acceptComponent(DeviceUpdater& deviceUpdater,
                                uint16_t timeBeforeReqFwData)
    {
        const std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_update_component_resp)>
            updateComponentResp{
                0x01,
                0x05,
                PLDM_UPDATE_COMPONENT,
                PLDM_SUCCESS,
                PLDM_CCR_COMP_CAN_BE_UPDATED,
                0x00,
                0x00,
                0x00,
                0x00,
                0x00,
                static_cast<uint8_t>(timeBeforeReqFwData),
                static_cast<uint8_t>(timeBeforeReqFwData >> 8)};
        return deviceUpdater.updateComponent(
            0, reinterpret_cast<const pldm_msg*>(updateComponentResp.data()),
            updateComponentResp.size() - sizeof(pldm_msg_hdr));
    }

    // Send a firmware device request with the given instance ID and payload
    // through DeviceUpdater::handleRequest; returns the completion code
    static uint8_t sendRequest(DeviceUpdater& deviceUpdater, uint8_t command,
                               uint8_t instanceId, std::vector<uint8_t> payload)
    {
        std::vector<uint8_t> request{static_cast<uint8_t>(0x80 | instanceId),
                                     PLDM_FWUP, command};
        request.insert(request.end(), payload.begin(), payload.end());
        auto response = deviceUpdater.handleRequest(
            command, reinterpret_cast<const pldm_msg*>(request.data()),
            payload.size());
        EXPECT_EQ(response.size(), sizeof(pldm_msg_hdr) + 1);
        EXPECT_EQ(response[0], instanceId);
        return response[sizeof(pldm_msg_hdr)];
    }

    int fd = -1;
    std::ifstream package;
    pkg::FirmwareDeviceIDRecord fwDeviceIDRecord;
    pkg::ComponentImageInfos compImageInfos;
    ComponentInfo compInfo;
};

TEST_F(DeviceUpdaterTest, validatePackage)
{
    constexpr uintmax_t testPkgSize = 1163;
    uintmax_t packageSize = package.tellg();
    EXPECT_EQ(packageSize, testPkgSize);

    package.seekg(0);
    std::vector<uint8_t> packageHeader(testPkgSize);
    package.read(new (packageHeader.data()) char, testPkgSize);

    auto parser = pkg::parsePkgHeader(packageHeader);
    EXPECT_NE(parser, nullptr);

    package.seekg(0);

    parser->parse(packageHeader);
    const auto& fwDeviceIDRecords = parser->getFwDeviceIDRecords();
    const auto& testPkgCompImageInfos = parser->getComponentImageInfos();

    EXPECT_EQ(fwDeviceIDRecords.size(), 1);
    EXPECT_EQ(compImageInfos.size(), 1);
    EXPECT_EQ(fwDeviceIDRecords[0], fwDeviceIDRecord);
    EXPECT_EQ(testPkgCompImageInfos, compImageInfos);
}

TEST_F(DeviceUpdaterTest, ReadPackage512B)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq{0x8A, 0x05, 0x15, 0x00, 0x00, 0x00,
                     0x00, 0x00, 0x02, 0x00, 0x00};
    constexpr uint8_t instanceId = 0x0A;
    constexpr uint8_t completionCode = PLDM_SUCCESS;
    constexpr uint32_t length = 512;
    auto requestMsg = reinterpret_cast<const pldm_msg*>(reqFwDataReq.data());
    auto response = deviceUpdater.requestFwData(
        requestMsg, sizeof(pldm_request_firmware_data_req));

    EXPECT_EQ(response.size(),
              sizeof(pldm_msg_hdr) + sizeof(completionCode) + length);
    auto responeMsg = reinterpret_cast<const pldm_msg*>(response.data());
    EXPECT_EQ(responeMsg->hdr.request, PLDM_RESPONSE);
    EXPECT_EQ(responeMsg->hdr.instance_id, instanceId);
    EXPECT_EQ(responeMsg->hdr.type, PLDM_FWUP);
    EXPECT_EQ(responeMsg->hdr.command, PLDM_REQUEST_FIRMWARE_DATA);
    EXPECT_EQ(response[sizeof(pldm_msg_hdr)], completionCode);

    const std::vector<uint8_t> compFirst512B{
        0x0A, 0x05, 0x15, 0x00, 0x48, 0xD2, 0x1E, 0x80, 0x2E, 0x77, 0x71, 0x2C,
        0x8E, 0xE3, 0x1F, 0x6F, 0x30, 0x76, 0x65, 0x08, 0xB8, 0x1B, 0x4B, 0x03,
        0x7E, 0x96, 0xD9, 0x2A, 0x36, 0x3A, 0xA2, 0xEE, 0x8A, 0x30, 0x21, 0x33,
        0xFC, 0x27, 0xE7, 0x3E, 0x56, 0x79, 0x0E, 0xBD, 0xED, 0x44, 0x96, 0x2F,
        0x84, 0xB5, 0xED, 0x19, 0x3A, 0x5E, 0x62, 0x2A, 0x6E, 0x41, 0x7E, 0xDC,
        0x2E, 0xBB, 0x87, 0x41, 0x7F, 0xCE, 0xF0, 0xD7, 0xE4, 0x0F, 0x95, 0x33,
        0x3B, 0xF9, 0x04, 0xF8, 0x1A, 0x92, 0x54, 0xFD, 0x33, 0xBA, 0xCD, 0xA6,
        0x08, 0x0D, 0x32, 0x2C, 0xEB, 0x75, 0xDC, 0xEA, 0xBA, 0x30, 0x94, 0x78,
        0x8C, 0x61, 0x58, 0xD0, 0x59, 0xF3, 0x29, 0x6D, 0x67, 0xD3, 0x26, 0x08,
        0x25, 0x1E, 0x69, 0xBB, 0x28, 0xB0, 0x61, 0xFB, 0x96, 0xA3, 0x8C, 0xBF,
        0x01, 0x94, 0xEB, 0x3A, 0x63, 0x6F, 0xC8, 0x0F, 0x42, 0x7F, 0xEB, 0x3D,
        0xA7, 0x8B, 0xE5, 0xD2, 0xFB, 0xB8, 0xD3, 0x15, 0xAA, 0xDF, 0x86, 0xAB,
        0x6E, 0x29, 0xB3, 0x12, 0x96, 0xB7, 0x86, 0xDA, 0xF9, 0xD7, 0x70, 0xAD,
        0xB6, 0x1A, 0x29, 0xB1, 0xA4, 0x2B, 0x6F, 0x63, 0xEE, 0x05, 0x9F, 0x35,
        0x49, 0xA1, 0xAB, 0xA2, 0x6F, 0x7C, 0xFC, 0x23, 0x09, 0x55, 0xED, 0xF7,
        0x35, 0xD8, 0x2F, 0x8F, 0xD2, 0xBD, 0x77, 0xED, 0x0C, 0x7A, 0xE9, 0xD3,
        0xF7, 0x90, 0xA7, 0x45, 0x97, 0xAA, 0x3A, 0x79, 0xC4, 0xF8, 0xD2, 0xFE,
        0xFB, 0xB3, 0x25, 0x86, 0x98, 0x6B, 0x98, 0x10, 0x15, 0xB3, 0xDD, 0x43,
        0x0B, 0x20, 0x5F, 0xE4, 0x62, 0xC8, 0xA1, 0x3E, 0x9C, 0xF3, 0xD8, 0xEA,
        0x15, 0xA1, 0x24, 0x94, 0x1C, 0xF5, 0xB4, 0x86, 0x04, 0x30, 0x2C, 0x84,
        0xB6, 0x29, 0xF6, 0x9D, 0x76, 0x6E, 0xD4, 0x0C, 0x1C, 0xBD, 0xF9, 0x95,
        0x7E, 0xAF, 0x62, 0x80, 0x14, 0xE6, 0x1C, 0x43, 0x51, 0x5C, 0xCA, 0x50,
        0xE1, 0x73, 0x3D, 0x75, 0x66, 0x52, 0x9E, 0xB6, 0x15, 0x7E, 0xF7, 0xE5,
        0xE2, 0xAF, 0x54, 0x75, 0x82, 0x3D, 0x55, 0xC7, 0x59, 0xD7, 0xBD, 0x8C,
        0x4B, 0x74, 0xD1, 0x3F, 0xA8, 0x1B, 0x0A, 0xF0, 0x5A, 0x32, 0x2B, 0xA7,
        0xA4, 0xBE, 0x38, 0x18, 0xAE, 0x69, 0xDC, 0x54, 0x7C, 0x60, 0xEF, 0x4F,
        0x0F, 0x7F, 0x5A, 0xA6, 0xC8, 0x3E, 0x59, 0xFD, 0xF5, 0x98, 0x26, 0x71,
        0xD0, 0xEF, 0x54, 0x47, 0x38, 0x1F, 0x18, 0x9D, 0x37, 0x9D, 0xF0, 0xCD,
        0x00, 0x73, 0x30, 0xD4, 0xB7, 0xDA, 0x2D, 0x36, 0xA1, 0xA9, 0xAD, 0x4F,
        0x9F, 0x17, 0xA5, 0xA1, 0x62, 0x18, 0x21, 0xDD, 0x0E, 0xB6, 0x72, 0xDE,
        0x17, 0xF0, 0x71, 0x94, 0xA9, 0x67, 0xB4, 0x75, 0xDB, 0x64, 0xF0, 0x6E,
        0x3D, 0x4E, 0x29, 0x45, 0x42, 0xC3, 0xDA, 0x1F, 0x9E, 0x31, 0x4D, 0x1B,
        0xA7, 0x9D, 0x07, 0xD9, 0x10, 0x75, 0x27, 0x92, 0x16, 0x35, 0xF5, 0x51,
        0x3E, 0x14, 0x00, 0xB4, 0xBD, 0x21, 0xAF, 0x90, 0xC5, 0xE5, 0xEE, 0xD0,
        0xB3, 0x7F, 0x61, 0xA5, 0x1B, 0x91, 0xD5, 0x66, 0x08, 0xB5, 0x16, 0x25,
        0xC2, 0x16, 0x53, 0xDC, 0xB5, 0xF1, 0xDD, 0xCF, 0x28, 0xDD, 0x57, 0x90,
        0x66, 0x33, 0x7B, 0x75, 0xF4, 0x8A, 0x19, 0xAC, 0x1F, 0x44, 0xC2, 0xF6,
        0x21, 0x07, 0xE9, 0xCC, 0xDD, 0xCF, 0x4A, 0x34, 0xA1, 0x24, 0x82, 0xF8,
        0xA1, 0x1D, 0x06, 0x90, 0x4B, 0x97, 0xB8, 0x10, 0xF2, 0x6A, 0x55, 0x30,
        0xD9, 0x4F, 0x94, 0xE7, 0x7C, 0xBB, 0x73, 0xA3, 0x5F, 0xC6, 0xF1, 0xDB,
        0x84, 0x3D, 0x29, 0x72, 0xD1, 0xAD, 0x2D, 0x77, 0x3F, 0x36, 0x24, 0x0F,
        0xC4, 0x12, 0xD7, 0x3C, 0x65, 0x6C, 0xE1, 0x5A, 0x32, 0xAA, 0x0B, 0xA3,
        0xA2, 0x72, 0x33, 0x00, 0x3C, 0x7E, 0x28, 0x36, 0x10, 0x90, 0x38, 0xFB};
    EXPECT_EQ(response, compFirst512B);
    EXPECT_EQ(deviceUpdater.getProgress(), 48);
}

TEST_F(DeviceUpdaterTest, UnhandledResponsesReportedToCaller)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    // A missing response cannot be handled, so the handlers report it to their
    // caller, which abandons the update with CancelUpdate.
    EXPECT_FALSE(deviceUpdater.passCompTable(0, nullptr, 0));
    EXPECT_FALSE(deviceUpdater.updateComponent(0, nullptr, 0));

    // Neither can a response with a non-zero completion code.
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> passCompTableResp{
        0x0A, 0x05, PLDM_PASS_COMPONENT_TABLE, PLDM_ERROR};
    EXPECT_FALSE(deviceUpdater.passCompTable(
        0, reinterpret_cast<const pldm_msg*>(passCompTableResp.data()),
        passCompTableResp.size() - sizeof(pldm_msg_hdr)));

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> updateComponentResp{
        0x0A, 0x05, PLDM_UPDATE_COMPONENT, PLDM_ERROR};
    EXPECT_FALSE(deviceUpdater.updateComponent(
        0, reinterpret_cast<const pldm_msg*>(updateComponentResp.data()),
        updateComponentResp.size() - sizeof(pldm_msg_hdr)));
}

TEST_F(DeviceUpdaterTest, RejectWrappedOffsetBeforeComponent)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    // The component starts at byte 139. In the affected implementation,
    // compOffset + offset wraps to zero and offset + length wraps to 373.
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq{0x8A, 0x05, 0x15, 0x75, 0xFF, 0xFF,
                     0xFF, 0x00, 0x02, 0x00, 0x00};
    auto requestMsg = reinterpret_cast<const pldm_msg*>(reqFwDataReq.data());
    auto response = deviceUpdater.requestFwData(
        requestMsg, sizeof(pldm_request_firmware_data_req));

    EXPECT_EQ(response.size(), sizeof(pldm_msg_hdr) + sizeof(uint8_t));
    EXPECT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_FWUP_DATA_OUT_OF_RANGE);
}

TEST_F(DeviceUpdaterTest, AllowBaselinePaddingAtComponentEnd)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq{0x8A, 0x05, 0x15, 0x00, 0x04, 0x00,
                     0x00, 0x20, 0x00, 0x00, 0x00};
    auto requestMsg = reinterpret_cast<const pldm_msg*>(reqFwDataReq.data());
    auto response = deviceUpdater.requestFwData(
        requestMsg, sizeof(pldm_request_firmware_data_req));

    EXPECT_EQ(response.size(), sizeof(pldm_msg_hdr) + sizeof(uint8_t) + 32);
    EXPECT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_TRUE(
        std::all_of(response.begin() + sizeof(pldm_msg_hdr) + sizeof(uint8_t),
                    response.end(), [](uint8_t value) { return value == 0; }));
}

TEST_F(DeviceUpdaterTest, RejectOffsetPastComponentEnd)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq{0x8A, 0x05, 0x15, 0x01, 0x04, 0x00,
                     0x00, 0x20, 0x00, 0x00, 0x00};
    auto requestMsg = reinterpret_cast<const pldm_msg*>(reqFwDataReq.data());
    auto response = deviceUpdater.requestFwData(
        requestMsg, sizeof(pldm_request_firmware_data_req));

    EXPECT_EQ(response.size(), sizeof(pldm_msg_hdr) + sizeof(uint8_t));
    EXPECT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_FWUP_DATA_OUT_OF_RANGE);
}

TEST_F(DeviceUpdaterTest, RejectUnexpectedDeviceRequest)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr)> request{
        0x8A, 0x05, PLDM_REQUEST_UPDATE};
    auto response = deviceUpdater.handleRequest(
        PLDM_REQUEST_UPDATE, reinterpret_cast<const pldm_msg*>(request.data()),
        0);

    const Response expected{0x0A, 0x05, PLDM_REQUEST_UPDATE,
                            PLDM_ERROR_UNSUPPORTED_PLDM_CMD};
    EXPECT_EQ(response, expected);
}

TEST_F(DeviceUpdaterTest, CompInfoOutlivesInventoryEntry)
{
    constexpr mctp_eid_t eid = 1;
    auto event = sdeventplus::Event::get_default();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    TestUpdateManager updateManager(event, reqHandler, instanceIdDb);

    // Bind to the map-owned entry, as UpdateManager::processStream does
    ComponentInfoMap componentInfoMap{{eid, compInfo}};
    DeviceUpdater deviceUpdater(eid, package, fwDeviceIDRecord, compImageInfos,
                                componentInfoMap.at(eid), 512, &updateManager);

    // InventoryManager::removeFDs() erases the entry mid-update
    componentInfoMap.erase(eid);

    // A successful RequestUpdate response defers sendPassCompTableRequest
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_update_resp)>
        requestUpdateResponse{0x00, 0x05, 0x10, 0x00, 0x00, 0x00, 0x00};
    auto responseMsg =
        reinterpret_cast<const pldm_msg*>(requestUpdateResponse.data());
    deviceUpdater.requestUpdate(eid, responseMsg,
                                sizeof(pldm_request_update_resp));

    // The deferred request preparation reads the component info; it must not
    // touch the erased entry (the send itself fails gracefully: no transport)
    sd_event_run(event.get(), std::chrono::microseconds(100000).count());

    EXPECT_EQ(deviceUpdater.getProgress(), 0);
}

TEST_F(DeviceUpdaterTest, FullUpdateProgress)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq{0x8A, 0x05, 0x15, 0x00, 0x00, 0x00,
                     0x00, 0x00, 0x02, 0x00, 0x00};
    auto requestMsg = reinterpret_cast<const pldm_msg*>(reqFwDataReq.data());
    auto response = deviceUpdater.requestFwData(
        requestMsg, sizeof(pldm_request_firmware_data_req));
    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_EQ(deviceUpdater.getProgress(), 48);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq2{0x8B, 0x05, 0x15, 0x00, 0x02, 0x00,
                      0x00, 0x00, 0x02, 0x00, 0x00};
    requestMsg = reinterpret_cast<const pldm_msg*>(reqFwDataReq2.data());
    response = deviceUpdater.requestFwData(
        requestMsg, sizeof(pldm_request_firmware_data_req));
    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_EQ(deviceUpdater.getProgress(), 97);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> verifyComplete = {
        0x8C, 0x05, 0x17, 0x0};
    requestMsg = reinterpret_cast<const pldm_msg*>(verifyComplete.data());
    response = deviceUpdater.verifyComplete(requestMsg, 1);

    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_EQ(deviceUpdater.getProgress(), 98);

    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 3> applyComplete = {
        0x8D, 0x05, 0x18, 0x0, 0x0, 0x0};
    requestMsg = reinterpret_cast<const pldm_msg*>(applyComplete.data());
    response = deviceUpdater.applyComplete(requestMsg, 3);
    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_EQ(deviceUpdater.getProgress(), 99);

    // ActivateFirmware response: header + completion_code + estimated_time
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 3>
        activateFirmwareResp = {0x0E, 0x05, 0x1A, 0x00, 0x00, 0x00};
    auto activateMsg =
        reinterpret_cast<const pldm_msg*>(activateFirmwareResp.data());
    deviceUpdater.activateFirmware(0, activateMsg, 3);
    EXPECT_EQ(deviceUpdater.getProgress(), 100);
}

TEST_F(DeviceUpdaterTest, PaddedLastChunkCompletesTransferProgress)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 1024, nullptr);

    // Transfer the first 1000 bytes of the 1024-byte component.
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        firstRequest{0x8A, 0x05, 0x15, 0x00, 0x00, 0x00,
                     0x00, 0xE8, 0x03, 0x00, 0x00};
    auto response = deviceUpdater.requestFwData(
        reinterpret_cast<const pldm_msg*>(firstRequest.data()),
        sizeof(pldm_request_firmware_data_req));
    ASSERT_EQ(response.size(), sizeof(pldm_msg_hdr) + sizeof(uint8_t) + 1000);
    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_EQ(deviceUpdater.getProgress(), 94);

    // The final request carries 24 component bytes and eight padding bytes.
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        lastRequest{0x8B, 0x05, 0x15, 0xE8, 0x03, 0x00,
                    0x00, 0x20, 0x00, 0x00, 0x00};
    response = deviceUpdater.requestFwData(
        reinterpret_cast<const pldm_msg*>(lastRequest.data()),
        sizeof(pldm_request_firmware_data_req));
    ASSERT_EQ(response.size(), sizeof(pldm_msg_hdr) + sizeof(uint8_t) + 32);
    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_TRUE(std::all_of(response.end() - 8, response.end(),
                            [](uint8_t value) { return value == 0; }));
    EXPECT_EQ(deviceUpdater.getProgress(), 97);
}

TEST_F(DeviceUpdaterTest, ActivationNotRequired)
{
    constexpr mctp_eid_t eid = 1;
    auto event = sdeventplus::Event::get_default();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(eid, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    // A device that needs no activation completes the update successfully
    EXPECT_CALL(updateManager, updateDeviceCompletion(eid, true)).Times(1);
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1>
        activateFirmwareResp{0x0E, 0x05, PLDM_ACTIVATE_FIRMWARE,
                             PLDM_FWUP_ACTIVATION_NOT_REQUIRED};
    deviceUpdater.activateFirmware(
        eid, reinterpret_cast<const pldm_msg*>(activateFirmwareResp.data()),
        activateFirmwareResp.size() - sizeof(pldm_msg_hdr));
    EXPECT_EQ(deviceUpdater.getProgress(), 100);
}

TEST(UpdateProgress, RejectInvalidTransfers)
{
    UpdateProgress progress(100);
    EXPECT_FALSE(progress.reportFwUpdate(101));
    EXPECT_TRUE(progress.reportFwUpdate(60));
    EXPECT_FALSE(progress.reportFwUpdate(41));
    EXPECT_EQ(progress.getProgress(), 58);

    progress.updateState(UpdateProgress::state::Verify);
    EXPECT_FALSE(progress.reportFwUpdate(1));

    UpdateProgress empty(0);
    EXPECT_FALSE(empty.reportFwUpdate(0));
}

TEST_F(DeviceUpdaterTest, DropsResponsesForAReleasedUpdater)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    std::optional<DeviceUpdater> deviceUpdater(
        std::in_place, 0, package, fwDeviceIDRecord, compImageInfos, compInfo,
        512, &updateManager);
    auto response = outstandingResponse(*deviceUpdater);
    auto checkedResponse = outstandingCheckedResponse(*deviceUpdater);

    // Reuse the same storage for a subsequent update. A late callback must
    // neither complete that update nor schedule CancelUpdate for it. Reusing
    // live storage also makes a missing guard observable without a sanitizer.
    deviceUpdater.reset();
    deviceUpdater.emplace(0, package, fwDeviceIDRecord, compImageInfos,
                          compInfo, 512, &updateManager);

    response(0, nullptr, 0);
    checkedResponse(0, nullptr, 0);
    EXPECT_EQ(sd_event_run(event.get(), 0), 0);
}

TEST_F(DeviceUpdaterTest, DropsCancelUpdateComponentResponseForAReleasedUpdater)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    std::optional<DeviceUpdater> deviceUpdater(
        std::in_place, 0, package, fwDeviceIDRecord, compImageInfos, compInfo,
        512, &updateManager);
    auto response = outstandingCancelComponentResponse(*deviceUpdater);

    deviceUpdater.reset();
    deviceUpdater.emplace(0, package, fwDeviceIDRecord, compImageInfos,
                          compInfo, 512, &updateManager);

    // Delivered, it would abandon the subsequent update with CancelUpdate
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> cancelCompResp{
        0x0A, 0x05, PLDM_CANCEL_UPDATE_COMPONENT, PLDM_SUCCESS};
    response(0, reinterpret_cast<const pldm_msg*>(cancelCompResp.data()),
             cancelCompResp.size() - sizeof(pldm_msg_hdr));
    EXPECT_EQ(sd_event_run(event.get(), 0), 0);
}

TEST_F(DeviceUpdaterTest, DeliversResponsesForALiveUpdater)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false));
    outstandingResponse(deviceUpdater)(0, nullptr, 0);
}

TEST_F(DeviceUpdaterTest, CancelsAfterAnUnhandledResponseForALiveUpdater)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    outstandingCheckedResponse(deviceUpdater)(0, nullptr, 0);
    // CancelUpdate is deferred; with no transport, its send reports failure.
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false));
    EXPECT_GT(sd_event_run(event.get(), 0), 0);
}

static_assert(!std::is_copy_constructible_v<DeviceUpdater>);
static_assert(!std::is_move_constructible_v<DeviceUpdater>);
static_assert(!std::is_copy_assignable_v<DeviceUpdater>);
static_assert(!std::is_move_assignable_v<DeviceUpdater>);

TEST_F(DeviceUpdaterTest, RetriedCompleteRequestsAreAnsweredWithoutEffect)
{
    // Two components: an ApplyComplete handled twice would move past the
    // second one to ActivateFirmware
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_TRANSFER_COMPLETE, 1,
                          {PLDM_FWUP_TRANSFER_SUCCESS}),
              PLDM_SUCCESS);
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_VERIFY_COMPLETE, 2,
                          {PLDM_FWUP_VERIFY_SUCCESS}),
              PLDM_SUCCESS);
    // The response to VerifyComplete was lost and the device retries it
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_VERIFY_COMPLETE, 2,
                          {PLDM_FWUP_VERIFY_SUCCESS}),
              PLDM_SUCCESS);
    EXPECT_EQ(componentIndexOf(deviceUpdater), 0);

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 3,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);
    ASSERT_EQ(componentIndexOf(deviceUpdater), 1);
    EXPECT_EQ(deviceUpdater.getProgress(), 49);

    // The retried ApplyComplete leaves the update at the second component
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 3,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);
    EXPECT_EQ(componentIndexOf(deviceUpdater), 1);
    EXPECT_EQ(deviceUpdater.getProgress(), 49);
}

TEST_F(DeviceUpdaterTest, RequestWithANewInstanceIdIsHandled)
{
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 3,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);
    ASSERT_EQ(componentIndexOf(deviceUpdater), 1);

    // Same command, new instance ID: a new request, not a retry
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 4,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);
    EXPECT_EQ(componentIndexOf(deviceUpdater), 0);
}

TEST_F(DeviceUpdaterTest, RequestThatFailedIsHandledAgain)
{
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    // A malformed ApplyComplete is not acted upon
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 5, {}),
              PLDM_ERROR_INVALID_DATA);
    EXPECT_EQ(componentIndexOf(deviceUpdater), 0);

    // The same instance ID again is handled, not answered as a retry
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 5,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);
    EXPECT_EQ(componentIndexOf(deviceUpdater), 1);
}

class ComponentFailureTest :
    public DeviceUpdaterTest,
    public testing::WithParamInterface<std::tuple<uint8_t, uint8_t>>
{};

TEST_P(ComponentFailureTest, CancelsTheComponentBeforeReportingTheFailure)
{
    const auto [command, result] = GetParam();
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    // The failure is not reported while the device's request is answered
    std::vector<uint8_t> payload{result};
    if (command == PLDM_APPLY_COMPLETE)
    {
        payload.insert(payload.end(), {0x00, 0x00});
    }
    EXPECT_EQ(sendRequest(deviceUpdater, command, 1, payload), PLDM_SUCCESS);

    // CancelUpdateComponent, then CancelUpdate, cannot be sent without a
    // transport: the update is abandoned and reported failed once
    testing::Mock::VerifyAndClearExpectations(&updateManager);
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false)).Times(1);
    while (sd_event_run(event.get(), 0) > 0)
    {}
}

INSTANTIATE_TEST_SUITE_P(
    DeviceUpdaterTest, ComponentFailureTest,
    testing::Values(
        std::make_tuple(PLDM_TRANSFER_COMPLETE,
                        PLDM_FWUP_TRANSFER_ERROR_IMAGE_CORRUPT),
        std::make_tuple(PLDM_VERIFY_COMPLETE,
                        PLDM_FWUP_VERIFY_ERROR_VERIFICATION_FAILURE),
        std::make_tuple(PLDM_APPLY_COMPLETE,
                        PLDM_FWUP_APPLY_FAILURE_MEMORY_ISSUE)));

TEST_F(DeviceUpdaterTest, CancelledComponentMovesOnToTheNextComponent)
{
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_TRANSFER_COMPLETE, 1,
                          {PLDM_FWUP_TRANSFER_ERROR_IMAGE_CORRUPT}),
              PLDM_SUCCESS);

    // The device accepts CancelUpdateComponent: the update goes on with the
    // next component and is not reported as failed
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> cancelResp{
        0x01, 0x05, PLDM_CANCEL_UPDATE_COMPONENT, PLDM_SUCCESS};
    outstandingCancelComponentResponse(
        deviceUpdater)(0, reinterpret_cast<const pldm_msg*>(cancelResp.data()),
                       cancelResp.size() - sizeof(pldm_msg_hdr));
    EXPECT_EQ(componentIndexOf(deviceUpdater), 1);
}

TEST_F(DeviceUpdaterTest, CanceledComponentFailsTheUpdateAfterActivation)
{
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    // The first component fails and the device accepts CancelUpdateComponent
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_TRANSFER_COMPLETE, 1,
                          {PLDM_FWUP_TRANSFER_ERROR_IMAGE_CORRUPT}),
              PLDM_SUCCESS);
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> cancelResp{
        0x01, 0x05, PLDM_CANCEL_UPDATE_COMPONENT, PLDM_SUCCESS};
    outstandingCancelComponentResponse(
        deviceUpdater)(0, reinterpret_cast<const pldm_msg*>(cancelResp.data()),
                       cancelResp.size() - sizeof(pldm_msg_hdr));
    ASSERT_EQ(componentIndexOf(deviceUpdater), 1);

    // The second component is transferred, verified and applied
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_TRANSFER_COMPLETE, 2,
                          {PLDM_FWUP_TRANSFER_SUCCESS}),
              PLDM_SUCCESS);
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_VERIFY_COMPLETE, 3,
                          {PLDM_FWUP_VERIFY_SUCCESS}),
              PLDM_SUCCESS);
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 4,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);

    // It is activated, but the update is reported as failed
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false)).Times(1);
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 3>
        activateFirmwareResp{0x0E, 0x05, 0x1A, 0x00, 0x00, 0x00};
    deviceUpdater.activateFirmware(
        0, reinterpret_cast<const pldm_msg*>(activateFirmwareResp.data()), 3);
}

TEST_F(DeviceUpdaterTest, RefusedCancelUpdateComponentAbandonsTheUpdate)
{
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_TRANSFER_COMPLETE, 1,
                          {PLDM_FWUP_TRANSFER_ERROR_IMAGE_CORRUPT}),
              PLDM_SUCCESS);

    // The device refuses CancelUpdateComponent: the update is abandoned with
    // CancelUpdate instead of waiting forever
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> cancelResp{
        0x01, 0x05, PLDM_CANCEL_UPDATE_COMPONENT,
        PLDM_FWUP_COMMAND_NOT_EXPECTED};
    outstandingCancelComponentResponse(
        deviceUpdater)(0, reinterpret_cast<const pldm_msg*>(cancelResp.data()),
                       cancelResp.size() - sizeof(pldm_msg_hdr));
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false)).Times(1);
    while (sd_event_run(event.get(), 0) > 0)
    {}
}

TEST_F(DeviceUpdaterTest, FirstRequestFwDataWaitIncludesTheEstimatedTime)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    // UpdateComponent accepted, the device needs 30 seconds before its first
    // RequestFirmwareData: the wait is bounded by UA_T2 plus that time
    ASSERT_TRUE(acceptComponent(deviceUpdater, 30));
    EXPECT_TRUE(fwDataTimerRunning(deviceUpdater));
    EXPECT_EQ(fwDataTimeoutOf(deviceUpdater), std::chrono::seconds(90));

    // The first RequestFirmwareData restarts the wait with UA_T2 alone
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) +
                                      sizeof(pldm_request_firmware_data_req)>
        reqFwDataReq{0x8A, 0x05, 0x15, 0x00, 0x00, 0x00,
                     0x00, 0x00, 0x02, 0x00, 0x00};
    auto response = deviceUpdater.requestFwData(
        reinterpret_cast<const pldm_msg*>(reqFwDataReq.data()),
        sizeof(pldm_request_firmware_data_req));
    ASSERT_EQ(response[sizeof(pldm_msg_hdr)], PLDM_SUCCESS);
    EXPECT_TRUE(fwDataTimerRunning(deviceUpdater));
    EXPECT_EQ(fwDataTimeoutOf(deviceUpdater), std::chrono::seconds(60));
}

TEST_F(DeviceUpdaterTest, FirstRequestFwDataWaitWithoutEstimatedTime)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);

    ASSERT_TRUE(acceptComponent(deviceUpdater, 0));
    EXPECT_TRUE(fwDataTimerRunning(deviceUpdater));
    EXPECT_EQ(fwDataTimeoutOf(deviceUpdater), std::chrono::seconds(60));
}

TEST_F(DeviceUpdaterTest, NoFirstRequestFwDataCancelsTheComponent)
{
    compImageInfos.push_back(compImageInfos.front());
    std::get<pkg::ApplicableComponents>(fwDeviceIDRecord) = {0, 1};
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);
    ASSERT_TRUE(acceptComponent(deviceUpdater, 30));

    // The device never sends RequestFirmwareData: the component is cancelled
    // and the update is not reported, so this updater stays to handle the
    // CancelUpdateComponent response
    reqFwDataTimedOut(deviceUpdater);

    // The device accepts CancelUpdateComponent: the update goes on with the
    // next component
    constexpr std::array<uint8_t, sizeof(pldm_msg_hdr) + 1> cancelResp{
        0x01, 0x05, PLDM_CANCEL_UPDATE_COMPONENT, PLDM_SUCCESS};
    outstandingCancelComponentResponse(
        deviceUpdater)(0, reinterpret_cast<const pldm_msg*>(cancelResp.data()),
                       cancelResp.size() - sizeof(pldm_msg_hdr));
    EXPECT_EQ(componentIndexOf(deviceUpdater), 1);
}

TEST_F(DeviceUpdaterTest, NoFirstRequestFwDataEndsTheUpdateOnce)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);
    ASSERT_TRUE(acceptComponent(deviceUpdater, 30));

    // Not reported while the timeout is handled
    reqFwDataTimedOut(deviceUpdater);

    // CancelUpdateComponent, then CancelUpdate, cannot be sent without a
    // transport: the update is abandoned and reported failed once
    testing::Mock::VerifyAndClearExpectations(&updateManager);
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false)).Times(1);
    while (sd_event_run(event.get(), 0) > 0)
    {}
}

TEST_F(DeviceUpdaterTest, RequestUpdateNotSentFailsTheUpdate)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    // RequestUpdate cannot be sent without a transport: the failure is not
    // reported while the caller starts the update
    deviceUpdater.startFwUpdateFlow();
    testing::Mock::VerifyAndClearExpectations(&updateManager);

    // It is reported once, from the event loop
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false)).Times(1);
    while (sd_event_run(event.get(), 0) > 0)
    {}
}

TEST_F(DeviceUpdaterTest, UpdateComponentNotSentCancelsTheUpdate)
{
    auto event = sdeventplus::Event::get_new();
    TestInstanceIdDb instanceIdDb;
    requester::Handler<requester::Request> reqHandler(
        nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
        std::chrono::milliseconds(100));
    testing::StrictMock<TestUpdateManager> updateManager(event, reqHandler,
                                                         instanceIdDb);
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, &updateManager);

    sendUpdateComponent(deviceUpdater);
    // CancelUpdate is deferred; with no transport, its send reports failure
    testing::Mock::VerifyAndClearExpectations(&updateManager);
    EXPECT_CALL(updateManager, updateDeviceCompletion(0, false));
    EXPECT_GT(sd_event_run(event.get(), 0), 0);
}

TEST_F(DeviceUpdaterTest, WaitsForVerifyAndApplyCompleteAreTimed)
{
    DeviceUpdater deviceUpdater(0, package, fwDeviceIDRecord, compImageInfos,
                                compInfo, 512, nullptr);
    EXPECT_FALSE(completionTimerRunning(deviceUpdater));

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_TRANSFER_COMPLETE, 1,
                          {PLDM_FWUP_TRANSFER_SUCCESS}),
              PLDM_SUCCESS);
    // A device that never sends VerifyComplete cannot hold the update
    EXPECT_TRUE(completionTimerRunning(deviceUpdater));

    // A malformed VerifyComplete leaves the wait timed
    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_VERIFY_COMPLETE, 2, {}),
              PLDM_ERROR_INVALID_DATA);
    EXPECT_TRUE(completionTimerRunning(deviceUpdater));

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_VERIFY_COMPLETE, 3,
                          {PLDM_FWUP_VERIFY_SUCCESS}),
              PLDM_SUCCESS);
    // Nor one that never sends ApplyComplete
    EXPECT_TRUE(completionTimerRunning(deviceUpdater));

    EXPECT_EQ(sendRequest(deviceUpdater, PLDM_APPLY_COMPLETE, 4,
                          {PLDM_FWUP_APPLY_SUCCESS, 0x00, 0x00}),
              PLDM_SUCCESS);
    EXPECT_FALSE(completionTimerRunning(deviceUpdater));
}
