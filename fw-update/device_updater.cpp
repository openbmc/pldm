#include "device_updater.hpp"

#include "activation.hpp"
#include "common/start_lifetime_as.hpp"
#include "events.hpp"
#include "pldmd/handler.hpp"
#include "update_manager.hpp"

#include <libpldm/firmware_update.h>

#include <phosphor-logging/lg2.hpp>

#include <algorithm>
#include <functional>

PHOSPHOR_LOG2_USING;

namespace pldm
{

namespace fw_update
{

// The highest percentage that component transfer can give
static constexpr uint8_t componentXferProgressPercent = 97;
static constexpr uint8_t componentVerifyProgressPercent = 98;
static constexpr uint8_t componentApplyProgressPercent = 99;
static constexpr uint8_t firmwareActivationProgressPercent = 100;

UpdateProgress::UpdateProgress(uint32_t totalSize) :
    progress{}, totalSize{totalSize}, totalUpdated{},
    currentState{state::Update}
{}

uint32_t UpdateProgress::getTotalSize() const
{
    return totalSize;
}
uint8_t UpdateProgress::getProgress() const
{
    return progress;
}

void UpdateProgress::updateState(state newState)
{
    switch (newState)
    {
        case state::Update:
            break;
        case state::Verify:
            progress = componentVerifyProgressPercent;
            break;
        case state::Apply:
            progress = componentApplyProgressPercent;
            break;
        default:
            warning("Invalid state {STATE} provided", "STATE", newState);
            return;
    };
    currentState = newState;
}

std::expected<void, std::string_view> UpdateProgress::reportFwUpdate(
    uint32_t amountUpdated)
{
    if (currentState != state::Update)
    {
        return std::unexpected("invalid state of device for update");
    }

    if (amountUpdated > totalSize)
    {
        return std::unexpected("transfer length exceeds component size");
    }

    if (amountUpdated + totalUpdated > totalSize)
    {
        return std::unexpected("transfer exceeds bytes left in component");
    }

    if (totalSize == 0)
    {
        return std::unexpected("invalid component size for update");
    }

    totalUpdated += amountUpdated;
    progress = static_cast<uint8_t>(std::floor(
        1.0 * componentXferProgressPercent * totalUpdated / totalSize));
    return {};
}

DeviceUpdater::DeviceUpdater(
    mctp_eid_t eid, std::istream& package,
    const pkg::FirmwareDeviceIDRecord& fwDeviceIDRecord,
    const pkg::ComponentImageInfos& compImageInfos,
    const ComponentInfo& compInfo, uint32_t maxTransferSize,
    UpdateManagerBase* updateManager, ComponentTargets componentTargets) :
    eid(eid), package(package), fwDeviceIDRecord(fwDeviceIDRecord),
    compImageInfos(compImageInfos), compInfo(compInfo),
    maxTransferSize(maxTransferSize), updateManager(updateManager),
    componentTargets(std::move(componentTargets)), activationComplete{false}
{
    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    // create as many progress objects as there are components
    // and initialize them with the size of each component
    for (const auto& applicableComponent : applicableComponents)
    {
        const auto& componentSize =
            std::get<6>(compImageInfos[applicableComponent]);
        progress.emplace_back(componentSize);
    }
    for (size_t index = 0; index < applicableComponents.size(); ++index)
    {
        report(events::generateTargetDetermined, index);
    }
}

void DeviceUpdater::report(EventGenerator generate, size_t index) const
{
    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    const auto& comp = compImageInfos[applicableComponents[index]];
    auto target = componentTargets.find(
        std::get<static_cast<size_t>(
            pkg::ComponentImageInfoPos::CompIdentifierPos)>(comp));
    if (target != componentTargets.end())
    {
        generate(target->second,
                 std::get<static_cast<size_t>(
                     pkg::ComponentImageInfoPos::CompVersionPos)>(comp));
    }
}

void DeviceUpdater::reportApplied(EventGenerator generate) const
{
    for (auto index : appliedComponents)
    {
        report(generate, index);
    }
}

void DeviceUpdater::reportAwaitingActivation() const
{
    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    for (auto index : appliedComponents)
    {
        auto applied =
            appliedActivationMethods.find(applicableComponents[index]);
        if (applied == appliedActivationMethods.end())
        {
            continue;
        }
        auto supports = [methods = applied->second](auto method) {
            return (methods & (1 << method)) != 0;
        };
        // Already running the new image
        if (supports(PLDM_ACTIVATION_AUTOMATIC) ||
            (selfContainedActivationRequested &&
             supports(PLDM_ACTIVATION_SELF_CONTAINED)))
        {
            continue;
        }
        report(events::generateAwaitToActivate, index);
    }
}

DeviceUpdater::~DeviceUpdater()
{
    aliveToken.reset();
    cancelGetStatusRequest();
}

void DeviceUpdater::cancelGetStatusRequest()
{
    if (getStatusInstanceId)
    {
        updateManager->handler.unregisterRequest(eid, *getStatusInstanceId,
                                                 PLDM_FWUP, PLDM_GET_STATUS);
        getStatusInstanceId.reset();
    }
}

void DeviceUpdater::completeUpdate(ActivationResult result)
{
    const bool success = result == ActivationResult::Succeeded;
    if (completionPending)
    {
        return;
    }
    completionPending = true;
    reportApplied(success ? events::generateUpdateSuccessful
                          : events::generateActivateFailed);
    if (success)
    {
        reportAwaitingActivation();
    }
    if (activationPollTimer)
    {
        activationPollTimer->stop();
    }
    if (activationDeadlineTimer)
    {
        activationDeadlineTimer->stop();
    }
    // Per-item completion destroys this updater. Let the dispatching request
    // or timer callback return before notifying the owner.
    pldmRequest = std::make_unique<sdeventplus::source::Defer>(
        updateManager->event, [this, success](auto&) {
            pldmRequest.reset();
            aliveToken.reset();
            cancelGetStatusRequest();
            activationComplete = success;
            if (success)
            {
                updateManager->updateActivationProgress();
            }
            updateManager->updateDeviceCompletion(eid, success);
        });
}

void DeviceUpdater::startFwUpdateFlow()
{
    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        throw pldm::InstanceIdError(instanceIdResult.error());
    }
    auto instanceId = instanceIdResult.value();
    // NumberOfComponents
    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    // PackageDataLength
    const auto& fwDevicePkgData =
        std::get<pkg::FirmwareDevicePackageData>(fwDeviceIDRecord);
    // ComponentImageSetVersionString
    const auto& compImageSetVersion =
        std::get<pkg::ComponentImageSetVersion>(fwDeviceIDRecord);
    variable_field compImgSetVerStrInfo{};
    compImgSetVerStrInfo.ptr =
        reinterpret_cast<const uint8_t*>(compImageSetVersion.data());
    compImgSetVerStrInfo.length =
        static_cast<uint8_t>(compImageSetVersion.size());

    Request request(
        sizeof(pldm_msg_hdr) + sizeof(struct pldm_request_update_req) +
        compImgSetVerStrInfo.length);
    auto requestMsg = new (request.data()) pldm_msg;

    auto rc = encode_request_update_req(
        instanceId, maxTransferSize, applicableComponents.size(),
        PLDM_FWUP_MIN_OUTSTANDING_REQ, fwDevicePkgData.size(),
        PLDM_STR_TYPE_ASCII, compImgSetVerStrInfo.length, &compImgSetVerStrInfo,
        requestMsg,
        sizeof(struct pldm_request_update_req) + compImgSetVerStrInfo.length);
    if (rc)
    {
        // Handle error scenario
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode request update request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_REQUEST_UPDATE, std::move(request),
        guarded(&DeviceUpdater::requestUpdate));
    if (rc)
    {
        // Handle error scenario
        error(
            "Failed to send request update for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
    }
}

void DeviceUpdater::requestUpdate(mctp_eid_t eid, const pldm_msg* response,
                                  size_t respMsgLen)
{
    if (response == nullptr || !respMsgLen)
    {
        // Handle error scenario
        error("No response received for request update for endpoint ID '{EID}'",
              "EID", eid);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    uint8_t completionCode = 0;
    uint16_t fdMetaDataLen = 0;
    uint8_t fdWillSendPkgData = 0;

    auto rc = decode_request_update_resp(response, respMsgLen, &completionCode,
                                         &fdMetaDataLen, &fdWillSendPkgData);
    if (rc)
    {
        error(
            "Failed to decode request update response for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }
    if (completionCode)
    {
        error(
            "Failure in request update response for endpoint ID '{EID}', completion code '{CC}'",
            "EID", eid, "CC", completionCode);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    // Optional fields DeviceMetaData and GetPackageData not handled
    pldmRequest = std::make_unique<sdeventplus::source::Defer>(
        updateManager->event,
        std::bind(&DeviceUpdater::sendPassCompTableRequest, this,
                  componentIndex));
}

void DeviceUpdater::sendPassCompTableRequest(size_t offset)
{
    pldmRequest.reset();

    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        throw pldm::InstanceIdError(instanceIdResult.error());
    }
    auto instanceId = instanceIdResult.value();
    // TransferFlag
    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    uint8_t transferFlag = 0;
    if (applicableComponents.size() == 1)
    {
        transferFlag = PLDM_START_AND_END;
    }
    else if (offset == 0)
    {
        transferFlag = PLDM_START;
    }
    else if (offset == applicableComponents.size() - 1)
    {
        transferFlag = PLDM_END;
    }
    else
    {
        transferFlag = PLDM_MIDDLE;
    }
    const auto& comp = compImageInfos[applicableComponents[offset]];
    // ComponentClassification
    CompClassification compClassification = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompClassificationPos)>(comp);
    // ComponentIdentifier
    CompIdentifier compIdentifier = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompIdentifierPos)>(comp);
    // ComponentClassificationIndex
    auto compKey = std::make_pair(compClassification, compIdentifier);
    auto compInfoIter = compInfo.find(compKey);
    if (compInfoIter == compInfo.end())
    {
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to find component classification '{CLASSIFICATION}' and identifier '{IDENTIFIER}' for endpoint ID '{EID}'",
            "CLASSIFICATION", compClassification, "IDENTIFIER", compIdentifier,
            "EID", eid);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }
    CompClassificationIndex compClassificationIndex =
        std::get<0>(compInfoIter->second);
    // ComponentComparisonStamp
    pkg::CompComparisonStamp compComparisonStamp = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompComparisonStampPos)>(comp);
    // ComponentVersionString
    const auto& compVersion = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompVersionPos)>(comp);
    variable_field compVerStrInfo{};
    compVerStrInfo.ptr = reinterpret_cast<const uint8_t*>(compVersion.data());
    compVerStrInfo.length = static_cast<uint8_t>(compVersion.size());

    Request request(
        sizeof(pldm_msg_hdr) + sizeof(struct pldm_pass_component_table_req) +
        compVerStrInfo.length);
    auto requestMsg = new (request.data()) pldm_msg;
    auto rc = encode_pass_component_table_req(
        instanceId, transferFlag, compClassification, compIdentifier,
        compClassificationIndex, compComparisonStamp, PLDM_STR_TYPE_ASCII,
        compVerStrInfo.length, &compVerStrInfo, requestMsg,
        sizeof(pldm_pass_component_table_req) + compVerStrInfo.length);
    if (rc)
    {
        // Handle error scenario
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode pass component table req for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_PASS_COMPONENT_TABLE,
        std::move(request), guarded(&DeviceUpdater::passCompTable));
    if (rc)
    {
        // Handle error scenario
        error(
            "Failed to send pass component table request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
    }
}

bool DeviceUpdater::passCompTable(mctp_eid_t eid, const pldm_msg* response,
                                  size_t respMsgLen)
{
    if (response == nullptr || !respMsgLen)
    {
        // Handle error scenario
        error(
            "No response received for pass component table for endpoint ID '{EID}'",
            "EID", eid);
        return false;
    }

    uint8_t completionCode = 0;
    uint8_t compResponse = 0;
    uint8_t compResponseCode = 0;

    auto rc =
        decode_pass_component_table_resp(response, respMsgLen, &completionCode,
                                         &compResponse, &compResponseCode);
    if (rc)
    {
        // Handle error scenario
        error(
            "Failed to decode pass component table response for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        return false;
    }
    if (completionCode)
    {
        // Handle error scenario
        error(
            "Failed to pass component table response for endpoint ID '{EID}', completion code '{CC}'",
            "EID", eid, "CC", completionCode);
        return false;
    }
    // Handle ComponentResponseCode

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    if (componentIndex == applicableComponents.size() - 1)
    {
        componentIndex = 0;
        pldmRequest = std::make_unique<sdeventplus::source::Defer>(
            updateManager->event,
            std::bind(&DeviceUpdater::sendUpdateComponentRequest, this,
                      componentIndex));
    }
    else
    {
        componentIndex++;
        pldmRequest = std::make_unique<sdeventplus::source::Defer>(
            updateManager->event,
            std::bind(&DeviceUpdater::sendPassCompTableRequest, this,
                      componentIndex));
    }
    return true;
}

void DeviceUpdater::sendUpdateComponentRequest(size_t offset)
{
    pldmRequest.reset();
    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        throw pldm::InstanceIdError(instanceIdResult.error());
    }
    auto instanceId = instanceIdResult.value();
    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    const auto& comp = compImageInfos[applicableComponents[offset]];
    // ComponentClassification
    CompClassification compClassification = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompClassificationPos)>(comp);
    // ComponentIdentifier
    CompIdentifier compIdentifier = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompIdentifierPos)>(comp);
    // ComponentClassificationIndex
    auto compKey = std::make_pair(compClassification, compIdentifier);
    auto compInfoIter = compInfo.find(compKey);
    if (compInfoIter == compInfo.end())
    {
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to find component classification '{CLASSIFICATION}' and identifier '{IDENTIFIER}' for endpoint ID '{EID}'",
            "CLASSIFICATION", compClassification, "IDENTIFIER", compIdentifier,
            "EID", eid);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }
    CompClassificationIndex compClassificationIndex =
        std::get<0>(compInfoIter->second);

    // UpdateOptionFlags
    bitfield32_t updateOptionFlags;
    updateOptionFlags.bits.bit0 = std::get<3>(comp)[0];
    // ComponentVersion
    const auto& compVersion = std::get<7>(comp);
    variable_field compVerStrInfo{};
    compVerStrInfo.ptr = reinterpret_cast<const uint8_t*>(compVersion.data());
    compVerStrInfo.length = static_cast<uint8_t>(compVersion.size());

    Request request(
        sizeof(pldm_msg_hdr) + sizeof(struct pldm_update_component_req) +
        compVerStrInfo.length);
    auto requestMsg = new (request.data()) pldm_msg;

    auto rc = encode_update_component_req(
        instanceId, compClassification, compIdentifier, compClassificationIndex,
        std::get<static_cast<size_t>(
            pkg::ComponentImageInfoPos::CompComparisonStampPos)>(comp),
        std::get<static_cast<size_t>(pkg::ComponentImageInfoPos::CompSizePos)>(
            comp),
        updateOptionFlags, PLDM_STR_TYPE_ASCII, compVerStrInfo.length,
        &compVerStrInfo, requestMsg,
        sizeof(pldm_update_component_req) + compVerStrInfo.length);
    if (rc)
    {
        // Handle error scenario
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode update component req for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_UPDATE_COMPONENT, std::move(request),
        guarded(&DeviceUpdater::updateComponent));
    if (rc)
    {
        // Handle error scenario
        error(
            "Failed to send update request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
    }
}

bool DeviceUpdater::updateComponent(mctp_eid_t eid, const pldm_msg* response,
                                    size_t respMsgLen)
{
    if (response == nullptr || !respMsgLen)
    {
        // Handle error scenario
        error(
            "No response received for update component with endpoint ID {EID}",
            "EID", eid);
        return false;
    }

    uint8_t completionCode = 0;
    uint8_t compCompatibilityResp = 0;
    uint8_t compCompatibilityRespCode = 0;
    bitfield32_t updateOptionFlagsEnabled{};
    uint16_t timeBeforeReqFWData = 0;

    auto rc = decode_update_component_resp(
        response, respMsgLen, &completionCode, &compCompatibilityResp,
        &compCompatibilityRespCode, &updateOptionFlagsEnabled,
        &timeBeforeReqFWData);
    if (rc)
    {
        error(
            "Failed to decode update request response for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        return false;
    }
    if (completionCode)
    {
        error(
            "Failed to update request response for endpoint ID '{EID}', completion code '{CC}'",
            "EID", eid, "CC", completionCode);
        return false;
    }

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    if (applicableComponents.empty())
    {
        error("No applicable components for endpoint ID '{EID}'", "EID", eid);
        return false;
    }
    const auto& comp = compImageInfos[applicableComponents[componentIndex]];
    const auto& compVersion = std::get<static_cast<size_t>(
        pkg::ComponentImageInfoPos::CompVersionPos)>(comp);

    if (compCompatibilityResp != PLDM_CCR_COMP_CAN_BE_UPDATED &&
        compCompatibilityResp != PLDM_CCR_COMP_CANNOT_BE_UPDATED)
    {
        error("Unknown compCompatibilityResp '{RESP}' for endpoint ID '{EID}'",
              "RESP", compCompatibilityResp, "EID", eid);
        return false;
    }

    if (compCompatibilityResp == PLDM_CCR_COMP_CANNOT_BE_UPDATED)
    {
        info(
            "Component at endpoint ID '{EID}' with version '{COMPONENT_VERSION}' cannot be updated, response code '{RESP_CODE}', skipping",
            "EID", eid, "COMPONENT_VERSION", compVersion, "RESP_CODE",
            compCompatibilityRespCode);
        report(events::generateUpdateNotApplicable, componentIndex);
        componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Failed;

        if (componentIndex == applicableComponents.size() - 1)
        {
            for (const auto& compStatus : componentUpdateStatus)
            {
                if (compStatus.second == ComponentUpdateStatus::Accepted)
                {
                    componentIndex = 0;
                    pldmRequest = std::make_unique<sdeventplus::source::Defer>(
                        updateManager->event,
                        std::bind(&DeviceUpdater::sendActivateFirmwareRequest,
                                  this));
                    return true;
                }
            }
            // No component was transferred to the firmware device, so abandon
            // the update.
            failAndCancelUpdate();
        }
        else
        {
            componentIndex++;
            pldmRequest = std::make_unique<sdeventplus::source::Defer>(
                updateManager->event,
                std::bind(&DeviceUpdater::sendUpdateComponentRequest, this,
                          componentIndex));
        }
        return true;
    }

    info(
        "Component at endpoint ID '{EID}' with version '{COMPONENT_VERSION}' can be updated",
        "EID", eid, "COMPONENT_VERSION", compVersion);
    report(events::generateTransferringToComponent, componentIndex);
    componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Accepted;
    createRequestFwDataTimer();
    return true;
}

void DeviceUpdater::createRequestFwDataTimer()
{
    reqFwDataTimer = std::make_unique<sdbusplus::Timer>([this]() -> void {
        componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Failed;
        sendCancelUpdateComponentRequest();
        report(events::generateTransferFailed, componentIndex);
        updateManager->updateDeviceCompletion(eid, false);
    });
}

Response DeviceUpdater::handleRequest(uint8_t command, const pldm_msg* request,
                                      size_t payloadLength)
{
    switch (command)
    {
        case PLDM_REQUEST_FIRMWARE_DATA:
            return requestFwData(request, payloadLength);
        case PLDM_TRANSFER_COMPLETE:
            return transferComplete(request, payloadLength);
        case PLDM_VERIFY_COMPLETE:
            return verifyComplete(request, payloadLength);
        case PLDM_APPLY_COMPLETE:
            return applyComplete(request, payloadLength);
        default:
            return responder::CmdHandler::ccOnlyResponse(
                request, PLDM_ERROR_UNSUPPORTED_PLDM_CMD);
    }
}

Response DeviceUpdater::requestFwData(const pldm_msg* request,
                                      size_t payloadLength)
{
    uint8_t completionCode = PLDM_SUCCESS;
    uint32_t offset = 0;
    uint32_t length = 0;
    Response response(sizeof(pldm_msg_hdr) + sizeof(completionCode), 0);
    auto responseMsg = new (response.data()) pldm_msg;
    auto rc = decode_request_firmware_data_req(request, payloadLength, &offset,
                                               &length);
    if (rc)
    {
        error(
            "Failed to decode request firmware date request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        rc = encode_request_firmware_data_resp(
            request->hdr.instance_id, PLDM_ERROR_INVALID_DATA, responseMsg,
            sizeof(completionCode));
        if (rc)
        {
            error(
                "Failed to encode request firmware date response for endpoint ID '{EID}', response code '{RC}'",
                "EID", eid, "RC", rc);
        }
        return response;
    }

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    const auto& comp = compImageInfos[applicableComponents[componentIndex]];
    auto compOffset = std::get<5>(comp);
    auto compSize = std::get<6>(comp);
    debug("Decoded fw request data at offset '{OFFSET}' and length '{LENGTH}' ",
          "OFFSET", offset, "LENGTH", length);
    if (length < PLDM_FWUP_BASELINE_TRANSFER_SIZE || length > maxTransferSize)
    {
        rc = encode_request_firmware_data_resp(
            request->hdr.instance_id, PLDM_FWUP_INVALID_TRANSFER_LENGTH,
            responseMsg, sizeof(completionCode));
        if (rc)
        {
            error(
                "Failed to encode request firmware date response for endpoint ID '{EID}', response code '{RC}'",
                "EID", eid, "RC", rc);
        }
        return response;
    }

    if (offset > compSize)
    {
        rc = encode_request_firmware_data_resp(
            request->hdr.instance_id, PLDM_FWUP_DATA_OUT_OF_RANGE, responseMsg,
            sizeof(completionCode));
        if (rc)
        {
            error(
                "Failed to encode request firmware date response for endpoint ID '{EID}', response code '{RC}'",
                "EID", eid, "RC", rc);
        }
        return response;
    }

    const auto componentBytesRemaining = compSize - offset;
    size_t padBytes = 0;
    if (length > componentBytesRemaining)
    {
        padBytes = length - componentBytesRemaining;
        if (padBytes > PLDM_FWUP_BASELINE_TRANSFER_SIZE)
        {
            rc = encode_request_firmware_data_resp(
                request->hdr.instance_id, PLDM_FWUP_DATA_OUT_OF_RANGE,
                responseMsg, sizeof(completionCode));
            if (rc)
            {
                error(
                    "Failed to encode request firmware date response for endpoint ID '{EID}', response code '{RC}'",
                    "EID", eid, "RC", rc);
            }
            return response;
        }
    }

    const auto dataBytes = length - padBytes;

    if (componentIndex < progress.size())
    {
        // technically this should never happen, as its an invariant
        // but check to prefer a failed fw update over a pldm crash
        const auto reported =
            progress[componentIndex].reportFwUpdate(dataBytes);
        if (!reported)
        {
            error(
                "Failed to update progress for endpoint ID '{EID}', error - {ERROR}",
                "EID", eid, "ERROR", reported.error());
        }
        updateManager->updateActivationProgress();
    }

    response.resize(sizeof(pldm_msg_hdr) + sizeof(completionCode) + length);
    responseMsg = new (response.data()) pldm_msg;
    package.seekg(static_cast<std::streamoff>(compOffset) + offset);
    package.read(
        reinterpret_cast<char*>(
            response.data() + sizeof(pldm_msg_hdr) + sizeof(completionCode)),
        dataBytes);
    rc = encode_request_firmware_data_resp(
        request->hdr.instance_id, completionCode, responseMsg,
        sizeof(completionCode));
    if (rc)
    {
        error(
            "Failed to encode request firmware date response for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        return response;
    }

    if (!reqFwDataTimer)
    {
        if (offset != 0)
        {
            warning("First data request is not at offset 0");
        }
        createRequestFwDataTimer();
    }

    if (reqFwDataTimer)
    {
        reqFwDataTimer->start(std::chrono::seconds(updateTimeoutSeconds),
                              false);
    }
    else
    {
        error(
            "Failed to start timer for handling request firmware data for endpoint ID {EID}",
            "EID", eid, "RC", rc);
    }

    return response;
}

Response DeviceUpdater::transferComplete(const pldm_msg* request,
                                         size_t payloadLength)
{
    uint8_t completionCode = PLDM_SUCCESS;
    Response response(sizeof(pldm_msg_hdr) + sizeof(completionCode), 0);
    auto responseMsg = new (response.data()) pldm_msg;

    if (reqFwDataTimer)
    {
        reqFwDataTimer->stop();
        reqFwDataTimer.reset();
    }

    uint8_t transferResult = 0;
    auto rc =
        decode_transfer_complete_req(request, payloadLength, &transferResult);
    if (rc)
    {
        error(
            "Failed to decode TransferComplete request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        rc = encode_transfer_complete_resp(request->hdr.instance_id,
                                           PLDM_ERROR_INVALID_DATA, responseMsg,
                                           sizeof(completionCode));
        if (rc)
        {
            error(
                "Failed to encode TransferComplete response for endpoint ID '{EID}', response code '{RC}'",
                "EID", eid, "RC", rc);
        }
        return response;
    }

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    const auto& comp = compImageInfos[applicableComponents[componentIndex]];
    const auto& compVersion = std::get<7>(comp);

    if (transferResult == PLDM_FWUP_TRANSFER_SUCCESS)
    {
        info(
            "Component endpoint ID '{EID}' and version '{COMPONENT_VERSION}' transfer complete.",
            "EID", eid, "COMPONENT_VERSION", compVersion);
        report(events::generateVerifyingAtComponent, componentIndex);
    }
    else
    {
        error(
            "Failure in transfer of the component endpoint ID '{EID}' and version '{COMPONENT_VERSION}' with transfer result - {RESULT}",
            "EID", eid, "COMPONENT_VERSION", compVersion, "RESULT",
            transferResult);
        report(events::generateTransferFailed, componentIndex);
        updateManager->updateDeviceCompletion(eid, false);
        componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Failed;
        sendCancelUpdateComponentRequest();
    }

    rc = encode_transfer_complete_resp(request->hdr.instance_id, completionCode,
                                       responseMsg, sizeof(completionCode));
    if (rc)
    {
        error(
            "Failed to encode transfer complete response of endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        return response;
    }

    return response;
}

Response DeviceUpdater::verifyComplete(const pldm_msg* request,
                                       size_t payloadLength)
{
    uint8_t completionCode = PLDM_SUCCESS;
    Response response(sizeof(pldm_msg_hdr) + sizeof(completionCode), 0);
    auto responseMsg = new (response.data()) pldm_msg;

    uint8_t verifyResult = 0;
    auto rc = decode_verify_complete_req(request, payloadLength, &verifyResult);
    if (rc)
    {
        error(
            "Failed to decode verify complete request of endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        rc = encode_verify_complete_resp(request->hdr.instance_id,
                                         PLDM_ERROR_INVALID_DATA, responseMsg,
                                         sizeof(completionCode));
        if (rc)
        {
            error(
                "Failed to encode verify complete response of endpoint ID '{EID}', response code '{RC}'.",
                "EID", eid, "RC", rc);
        }
        return response;
    }

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    const auto& comp = compImageInfos[applicableComponents[componentIndex]];
    const auto& compVersion = std::get<7>(comp);
    if (componentIndex < progress.size())
    {
        progress[componentIndex].updateState(UpdateProgress::state::Verify);
        updateManager->updateActivationProgress();
    }
    if (verifyResult == PLDM_FWUP_VERIFY_SUCCESS)
    {
        info(
            "Component endpoint ID '{EID}' and version '{COMPONENT_VERSION}' verification complete.",
            "EID", eid, "COMPONENT_VERSION", compVersion);
        report(events::generateInstallingOnComponent, componentIndex);
    }
    else
    {
        error(
            "Failed to verify component endpoint ID '{EID}' and version '{COMPONENT_VERSION}' with transfer result - '{RESULT}'",
            "EID", eid, "COMPONENT_VERSION", compVersion, "RESULT",
            verifyResult);
        report(events::generateVerificationFailed, componentIndex);
        updateManager->updateDeviceCompletion(eid, false);
        componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Failed;
        sendCancelUpdateComponentRequest();
    }

    rc = encode_verify_complete_resp(request->hdr.instance_id, completionCode,
                                     responseMsg, sizeof(completionCode));
    if (rc)
    {
        error(
            "Failed to encode verify complete response for endpoint ID '{EID}', response code - {RC}",
            "EID", eid, "RC", rc);
        return response;
    }

    return response;
}

Response DeviceUpdater::applyComplete(const pldm_msg* request,
                                      size_t payloadLength)
{
    uint8_t completionCode = PLDM_SUCCESS;
    Response response(sizeof(pldm_msg_hdr) + sizeof(completionCode), 0);
    auto responseMsg = new (response.data()) pldm_msg;

    uint8_t applyResult = 0;
    bitfield16_t compActivationModification{};
    auto rc = decode_apply_complete_req(request, payloadLength, &applyResult,
                                        &compActivationModification);
    if (rc)
    {
        error(
            "Failed to decode apply complete request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        rc = encode_apply_complete_resp(request->hdr.instance_id,
                                        PLDM_ERROR_INVALID_DATA, responseMsg,
                                        sizeof(completionCode));
        if (rc)
        {
            error(
                "Failed to encode apply complete response for endpoint ID '{EID}', response code '{RC}'",
                "EID", eid, "RC", rc);
        }
        return response;
    }

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    const auto& comp = compImageInfos[applicableComponents[componentIndex]];
    const auto& compVersion = std::get<7>(comp);

    if (applyResult == PLDM_FWUP_APPLY_SUCCESS ||
        applyResult == PLDM_FWUP_APPLY_SUCCESS_WITH_ACTIVATION_METHOD)
    {
        info(
            "Component endpoint ID '{EID}' with '{COMPONENT_VERSION}' apply complete.",
            "EID", eid, "COMPONENT_VERSION", compVersion);
        auto key = std::make_pair(std::get<0>(comp), std::get<1>(comp));
        auto inventory = compInfo.find(key);
        CompActivationMethods methods =
            inventory == compInfo.end() ? 0 : std::get<1>(inventory->second);
        if (applyResult == PLDM_FWUP_APPLY_SUCCESS_WITH_ACTIVATION_METHOD)
        {
            methods = compActivationModification.value;
        }
        appliedActivationMethods[applicableComponents[componentIndex]] =
            methods;
        appliedComponents.push_back(componentIndex);
        if (componentIndex < progress.size())
        {
            progress[componentIndex].updateState(UpdateProgress::state::Apply);
            updateManager->updateActivationProgress();
        }
        // Confirm the FD state before moving on to the next component
        pldmRequest = std::make_unique<sdeventplus::source::Defer>(
            updateManager->event, [this](auto&) {
                pldmRequest.reset();
                if (sendGetStatusRequest(&DeviceUpdater::handleApplyState))
                {
                    handleApplyState(eid, nullptr, 0);
                }
            });
    }
    else
    {
        error(
            "Failed to apply component endpoint ID '{EID}' and version '{COMPONENT_VERSION}', error - {ERROR}",
            "EID", eid, "COMPONENT_VERSION", compVersion, "ERROR", applyResult);
        report(events::generateActivateFailed, componentIndex);
        updateManager->updateDeviceCompletion(eid, false);
        componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Failed;
        sendCancelUpdateComponentRequest();
    }

    rc = encode_apply_complete_resp(request->hdr.instance_id, completionCode,
                                    responseMsg, sizeof(completionCode));
    if (rc)
    {
        error(
            "Failed to encode apply complete response for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        return response;
    }

    return response;
}

void DeviceUpdater::handleApplyState(mctp_eid_t eid, const pldm_msg* response,
                                     size_t respMsgLen)
{
    getStatusInstanceId.reset();
    auto status = parseGetStatusResponse(eid, response, respMsgLen);
    if (status && status->current_state == PLDM_FD_STATE_READY_XFER &&
        status->aux_state == PLDM_FD_IDLE_LEARN_COMPONENTS_READ_XFER &&
        status->aux_state_status == PLDM_FD_AUX_STATE_IN_PROGRESS_OR_SUCCESS)
    {
        const auto& applicableComponents =
            std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
        if (componentIndex == applicableComponents.size() - 1)
        {
            componentIndex = 0;
            componentUpdateStatus.clear();
            componentUpdateStatus[componentIndex] =
                ComponentUpdateStatus::Accepted;
            pldmRequest = std::make_unique<sdeventplus::source::Defer>(
                updateManager->event,
                std::bind(&DeviceUpdater::sendActivateFirmwareRequest, this));
        }
        else
        {
            componentIndex++;
            componentUpdateStatus[componentIndex] =
                ComponentUpdateStatus::Accepted;
            pldmRequest = std::make_unique<sdeventplus::source::Defer>(
                updateManager->event,
                std::bind(&DeviceUpdater::sendUpdateComponentRequest, this,
                          componentIndex));
        }
        return;
    }

    if (status)
    {
        error(
            "Invalid post-apply status for endpoint ID '{EID}', state '{STATE}', auxiliary state '{AUX_STATE}', status '{AUX_STATUS}'",
            "EID", eid, "STATE", status->current_state, "AUX_STATE",
            status->aux_state, "AUX_STATUS", status->aux_state_status);
    }
    report(events::generateActivateFailed, componentIndex);
    if (status && status->current_state == PLDM_FD_STATE_IDLE)
    {
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }
    failAndCancelUpdate();
}

void DeviceUpdater::sendActivateFirmwareRequest()
{
    pldmRequest.reset();
    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        throw pldm::InstanceIdError(instanceIdResult.error());
    }
    auto instanceId = instanceIdResult.value();
    Request request(
        sizeof(pldm_msg_hdr) + sizeof(struct pldm_activate_firmware_req));
    auto requestMsg = new (request.data()) pldm_msg;

    selfContainedActivationRequested = shouldRequestSelfContainedActivation();
    auto rc = encode_activate_firmware_req(
        instanceId,
        selfContainedActivationRequested
            ? PLDM_ACTIVATE_SELF_CONTAINED_COMPONENTS
            : PLDM_NOT_ACTIVATE_SELF_CONTAINED_COMPONENTS,
        requestMsg, sizeof(pldm_activate_firmware_req));
    if (rc)
    {
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode activate firmware req for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_ACTIVATE_FIRMWARE, std::move(request),
        guarded(&DeviceUpdater::activateFirmware));
    if (rc)
    {
        error(
            "Failed to send activate firmware request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
    }
}

void DeviceUpdater::activateFirmware(mctp_eid_t eid, const pldm_msg* response,
                                     size_t respMsgLen)
{
    if (response == nullptr || !respMsgLen)
    {
        // Handle error scenario
        error(
            "No response received for activate firmware for endpoint ID '{EID}'",
            "EID", eid);
        reportApplied(events::generateActivateFailed);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    uint8_t completionCode = 0;
    uint16_t estimatedTimeForActivation = 0;

    auto rc = decode_activate_firmware_resp(
        response, respMsgLen, &completionCode, &estimatedTimeForActivation);
    if (rc)
    {
        // Handle error scenario
        error(
            "Failed to decode activate firmware response for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        reportApplied(events::generateActivateFailed);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }
    if (completionCode == PLDM_FWUP_ACTIVATION_NOT_REQUIRED)
    {
        // The firmware was activated automatically when apply completed
        info("Firmware activation not required for endpoint ID '{EID}'", "EID",
             eid);
    }
    else if (completionCode)
    {
        // Handle error scenario
        error(
            "Failed to activate firmware response for endpoint ID '{EID}', completion code '{CC}'",
            "EID", eid, "CC", completionCode);
        reportApplied(events::generateActivateFailed);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    if (selfContainedActivationRequested)
    {
        startSelfContainedActivationPolling(estimatedTimeForActivation);
        return;
    }

    activationComplete = true;
    updateManager->updateActivationProgress();
    reportApplied(events::generateUpdateSuccessful);
    reportAwaitingActivation();
    updateManager->updateDeviceCompletion(eid, true);
}

int DeviceUpdater::sendGetStatusRequest(
    void (DeviceUpdater::*handler)(mctp_eid_t, const pldm_msg*, size_t))
{
    if (getStatusInstanceId)
    {
        return PLDM_ERROR_NOT_READY;
    }
    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        error(
            "Failed to allocate instance ID for get status request for endpoint ID '{EID}'",
            "EID", eid);
        return PLDM_ERROR;
    }
    auto instanceId = instanceIdResult.value();
    Request request(sizeof(pldm_msg_hdr));
    auto* requestMsg = std::start_lifetime_as<pldm_msg>(request.data());

    auto rc = encode_get_status_req(instanceId, requestMsg,
                                    PLDM_GET_STATUS_REQ_BYTES);
    if (rc)
    {
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode get status req for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        return rc;
    }

    getStatusInstanceId = instanceId;
    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_GET_STATUS, std::move(request),
        guarded(handler));
    if (rc)
    {
        getStatusInstanceId.reset();
        error(
            "Failed to send get status request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
    }
    return rc;
}

std::optional<pldm_get_status_resp> DeviceUpdater::parseGetStatusResponse(
    mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen)
{
    if (response == nullptr || !respMsgLen)
    {
        error("No response received for get status for endpoint ID '{EID}'",
              "EID", eid);
        return std::nullopt;
    }

    pldm_get_status_resp status{};
    // The packed response cannot provide an aligned decoder output pointer.
    bitfield32_t updateOptionFlagsEnabled{};
    auto rc = decode_get_status_resp(
        response, respMsgLen, &status.completion_code, &status.current_state,
        &status.previous_state, &status.aux_state, &status.aux_state_status,
        &status.progress_percent, &status.reason_code,
        &updateOptionFlagsEnabled);
    if (rc || status.completion_code)
    {
        error(
            "Failed to parse get status response for endpoint ID '{EID}', response code '{RC}', completion code '{CC}'",
            "EID", eid, "RC", rc, "CC", status.completion_code);
        return std::nullopt;
    }

    status.update_option_flags_enabled = updateOptionFlagsEnabled;
    return status;
}

bool DeviceUpdater::shouldRequestSelfContainedActivation() const
{
    bool capable = false;
    bool requested = updateManager->isApplyTimeImmediate();
    for (const auto& [index, methods] : appliedActivationMethods)
    {
        capable |= (methods & (1 << PLDM_ACTIVATION_SELF_CONTAINED)) != 0;
        requested |= std::get<static_cast<size_t>(
            pkg::ComponentImageInfoPos::ReqCompActivationMethodPos)>(
                         compImageInfos[index])
                         .test(PLDM_ACTIVATION_SELF_CONTAINED);
    }
    return capable && requested;
}

void DeviceUpdater::startSelfContainedActivationPolling(uint16_t estimatedTime)
{
    const std::chrono::seconds estimate{estimatedTime};
    if (estimate > maxActivationWait)
    {
        warning(
            "Limiting self-contained activation wait for endpoint ID '{EID}' to '{MAX}' seconds, estimated time '{TIME}' seconds",
            "EID", eid, "MAX", maxActivationWait.count(), "TIME",
            estimatedTime);
    }
    const auto wait =
        std::clamp(estimate, minActivationWait, maxActivationWait);
    activationDeadline = std::chrono::steady_clock::now() + wait;
    info(
        "Waiting for self-contained activation for endpoint ID '{EID}', estimated time '{TIME}' seconds",
        "EID", eid, "TIME", estimatedTime);
    try
    {
        activationDeadlineTimer = std::make_unique<
            sdbusplus::Timer>(updateManager->event.get(), [this]() {
            error("Self-contained activation timed out for endpoint ID '{EID}'",
                  "EID", eid);
            completeUpdate(ActivationResult::Failed);
        });
        activationDeadlineTimer->start(wait, false);
        scheduleActivationPoll();
    }
    catch (const std::runtime_error& e)
    {
        error(
            "Failed to arm activation deadline for endpoint ID '{EID}': {ERROR}",
            "EID", eid, "ERROR", e);
        completeUpdate(ActivationResult::Failed);
    }
}

void DeviceUpdater::scheduleActivationPoll()
{
    const auto remaining =
        activationDeadline - std::chrono::steady_clock::now();
    if (remaining <= std::chrono::steady_clock::duration::zero())
    {
        error("Self-contained activation timed out for endpoint ID '{EID}'",
              "EID", eid);
        completeUpdate(ActivationResult::Failed);
        return;
    }
    try
    {
        if (!activationPollTimer)
        {
            activationPollTimer = std::make_unique<sdbusplus::Timer>(
                updateManager->event.get(),
                [this]() { pollActivationStatus(); });
        }
        activationPollTimer->start(
            std::min(std::chrono::duration_cast<std::chrono::microseconds>(
                         remaining),
                     std::chrono::duration_cast<std::chrono::microseconds>(
                         activationPollInterval)),
            false);
    }
    catch (const std::runtime_error& e)
    {
        error(
            "Failed to arm activation poll timer for endpoint ID '{EID}': {ERROR}",
            "EID", eid, "ERROR", e);
        completeUpdate(ActivationResult::Failed);
    }
}

void DeviceUpdater::pollActivationStatus()
{
    if (sendGetStatusRequest(&DeviceUpdater::handleActivationResponse))
    {
        scheduleActivationPoll();
    }
}

void DeviceUpdater::handleActivationResponse(
    mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen)
{
    getStatusInstanceId.reset();
    if (completionPending)
    {
        return;
    }
    if (response == nullptr || !respMsgLen)
    {
        // Activation may temporarily make the FD unresponsive.
        scheduleActivationPoll();
        return;
    }
    handleActivationStatus(parseGetStatusResponse(eid, response, respMsgLen));
}

void DeviceUpdater::handleActivationStatus(
    const std::optional<pldm_get_status_resp>& status)
{
    if (!status)
    {
        completeUpdate(ActivationResult::Failed);
        return;
    }

    if (status->aux_state == PLDM_FD_IDLE_SELF_CONTAINED_ACTIVATION_FAILURE ||
        status->aux_state_status != PLDM_FD_AUX_STATE_IN_PROGRESS_OR_SUCCESS)
    {
        error(
            "Device reported self-contained activation failure for endpoint ID '{EID}', aux state '{AUX_STATE}', aux state status '{AUX_STATUS}'",
            "EID", eid, "AUX_STATE", status->aux_state, "AUX_STATUS",
            status->aux_state_status);
        completeUpdate(ActivationResult::Failed);
        return;
    }

    if (status->current_state == PLDM_FD_STATE_IDLE &&
        status->aux_state == PLDM_FD_IDLE_LEARN_COMPONENTS_READ_XFER)
    {
        const bool activationReason =
            status->reason_code == PLDM_FD_INITIALIZATION ||
            status->reason_code == PLDM_FD_ACTIVATE_FW;
        const bool activated =
            activationReason &&
            std::chrono::steady_clock::now() <= activationDeadline;
        completeUpdate(
            activated ? ActivationResult::Succeeded : ActivationResult::Failed);
        return;
    }

    if (status->current_state == PLDM_FD_STATE_ACTIVATE &&
        (status->aux_state == PLDM_FD_OPERATION_IN_PROGRESS ||
         status->aux_state == PLDM_FD_OPERATION_SUCCESSFUL))
    {
        scheduleActivationPoll();
        return;
    }

    error(
        "Unexpected state while polling self-contained activation for endpoint ID '{EID}', state '{STATE}', aux state '{AUX_STATE}', aux state status '{AUX_STATUS}'",
        "EID", eid, "STATE", status->current_state, "AUX_STATE",
        status->aux_state, "AUX_STATUS", status->aux_state_status);
    completeUpdate(ActivationResult::Failed);
}

void DeviceUpdater::sendCancelUpdateComponentRequest()
{
    pldmRequest.reset();
    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        throw pldm::InstanceIdError(instanceIdResult.error());
    }
    auto instanceId = instanceIdResult.value();
    Request request(sizeof(pldm_msg_hdr));
    auto requestMsg = new (request.data()) pldm_msg;

    auto rc = encode_cancel_update_component_req(
        instanceId, requestMsg, PLDM_CANCEL_UPDATE_COMPONENT_REQ_BYTES);
    if (rc)
    {
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode cancel update component request for endpoint ID '{EID}', component index '{COMPONENT_INDEX}', response code '{RC}'",
            "EID", eid, "COMPONENT_INDEX", componentIndex, "RC", rc);
        return;
    }

    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_CANCEL_UPDATE_COMPONENT,
        std::move(request), guarded(&DeviceUpdater::cancelUpdateComponent));
    if (rc)
    {
        error(
            "Failed to send cancel update component request for endpoint ID '{EID}', component index '{COMPONENT_INDEX}', response code '{RC}'",
            "EID", eid, "COMPONENT_INDEX", componentIndex, "RC", rc);
    }
}

void DeviceUpdater::cancelUpdateComponent(
    mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen)
{
    // Check if response is valid
    if (response == nullptr || !respMsgLen)
    {
        error(
            "No response received for cancel update component for endpoint ID '{EID}'",
            "EID", eid);
        return;
    }

    uint8_t completionCode = 0;
    auto rc = decode_cancel_update_component_resp(response, respMsgLen,
                                                  &completionCode);
    if (rc)
    {
        error(
            "Failed to decode cancel update component response for endpoint ID '{EID}', component index '{COMPONENT_INDEX}', completion code '{CC}'",
            "EID", eid, "COMPONENT_INDEX", componentIndex, "CC",
            completionCode);
        return;
    }
    if (completionCode)
    {
        error(
            "Failed to cancel update component for endpoint ID '{EID}', component index '{COMPONENT_INDEX}', completion code '{CC}'",
            "EID", eid, "COMPONENT_INDEX", componentIndex, "CC",
            completionCode);
        return;
    }

    const auto& applicableComponents =
        std::get<pkg::ApplicableComponents>(fwDeviceIDRecord);
    // Check if this is the last component being cancelled
    if (componentIndex == applicableComponents.size() - 1)
    {
        for (auto& compStatus : componentUpdateStatus)
        {
            if (compStatus.second == ComponentUpdateStatus::Accepted)
            {
                // If at least one component update succeeded, proceed with
                // activation
                componentIndex = 0;
                componentUpdateStatus.clear();
                pldmRequest = std::make_unique<sdeventplus::source::Defer>(
                    updateManager->event,
                    std::bind(&DeviceUpdater::sendActivateFirmwareRequest,
                              this));
                return;
            }
        }
        // No component update succeeded, so abandon the update.
        failAndCancelUpdate();
    }
    else
    {
        // Move to next component and update its status
        componentIndex++;
        componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Accepted;
        pldmRequest = std::make_unique<sdeventplus::source::Defer>(
            updateManager->event,
            std::bind(&DeviceUpdater::sendUpdateComponentRequest, this,
                      componentIndex));
    }
}

void DeviceUpdater::failAndCancelUpdate()
{
    // The update is abandoned after the firmware device has entered update
    // mode, so take the device out of update mode rather than leaving it until
    // its FD_T1 timeout. Record the current component as failed and send
    // CancelUpdate; the device completion is reported when the CancelUpdate
    // response is received.
    componentUpdateStatus[componentIndex] = ComponentUpdateStatus::Failed;
    pldmRequest = std::make_unique<sdeventplus::source::Defer>(
        updateManager->event,
        std::bind(&DeviceUpdater::sendCancelUpdateRequest, this));
}

void DeviceUpdater::sendCancelUpdateRequest()
{
    pldmRequest.reset();
    auto instanceIdResult = updateManager->instanceIdDb.next(eid);
    if (!instanceIdResult)
    {
        updateManager->updateDeviceCompletion(eid, false);
        throw pldm::InstanceIdError(instanceIdResult.error());
    }
    auto instanceId = instanceIdResult.value();
    Request request(sizeof(pldm_msg_hdr));
    auto* requestMsg = std::start_lifetime_as<pldm_msg>(request.data());

    auto rc = encode_cancel_update_req(instanceId, requestMsg,
                                       PLDM_CANCEL_UPDATE_REQ_BYTES);
    if (rc)
    {
        updateManager->instanceIdDb.free(eid, instanceId);
        error(
            "Failed to encode cancel update request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
        return;
    }

    rc = updateManager->handler.registerRequest(
        eid, instanceId, PLDM_FWUP, PLDM_CANCEL_UPDATE, std::move(request),
        guarded(&DeviceUpdater::cancelUpdate));
    if (rc)
    {
        error(
            "Failed to send cancel update request for endpoint ID '{EID}', response code '{RC}'",
            "EID", eid, "RC", rc);
        updateManager->updateDeviceCompletion(eid, false);
    }
}

void DeviceUpdater::cancelUpdate(mctp_eid_t eid, const pldm_msg* response,
                                 size_t respMsgLen)
{
    if (response == nullptr || !respMsgLen)
    {
        error("No response received for cancel update for endpoint ID '{EID}'",
              "EID", eid);
    }
    else
    {
        uint8_t completionCode = 0;
        bool8_t nonFunctioningComponentIndication = false;
        bitfield64_t nonFunctioningComponentBitmap{0};
        auto rc = decode_cancel_update_resp(
            response, respMsgLen, &completionCode,
            &nonFunctioningComponentIndication, &nonFunctioningComponentBitmap);
        if (rc)
        {
            error(
                "Failed to decode cancel update response for endpoint ID '{EID}', response code '{RC}'",
                "EID", eid, "RC", rc);
        }
        else if (completionCode)
        {
            error(
                "Failed to cancel update for endpoint ID '{EID}', completion code '{CC}'",
                "EID", eid, "CC", completionCode);
        }
    }

    // CancelUpdate is only sent when the update is abandoned, so the device
    // update did not complete whatever the CancelUpdate response. If the
    // CancelUpdate itself fails, the firmware device exits update mode when
    // its FD_T1 timeout expires.
    updateManager->updateDeviceCompletion(eid, false);
}

uint8_t DeviceUpdater::getProgress() const
{
    if (progress.empty())
    {
        return 0;
    }

    if (activationComplete)
    {
        return firmwareActivationProgressPercent;
    }

    uint64_t totalSize = 0;
    uint64_t weightedProgress = 0;
    for (const auto& el : progress)
    {
        totalSize += el.getTotalSize();
        weightedProgress +=
            el.getTotalSize() * static_cast<uint64_t>(el.getProgress());
    }

    if (totalSize == 0)
    {
        error("total component size is 0 on eid {EID}", "EID", eid);
        return 0;
    }

    const double percentage =
        static_cast<double>(weightedProgress) / static_cast<double>(totalSize);

    return static_cast<uint8_t>(std::floor(percentage));
}

} // namespace fw_update

} // namespace pldm
