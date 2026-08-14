#include "update_manager.hpp"

#include "activation.hpp"
#include "common/utils.hpp"
#include "package_parser.hpp"
#include "pldmd/handler.hpp"
#include "systemd_interface.hpp"

#include <sys/stat.h>

#include <phosphor-logging/lg2.hpp>
#include <sdeventplus/source/event.hpp>
#include <xyz/openbmc_project/Common/error.hpp>

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

PHOSPHOR_LOG2_USING;

namespace pldm
{

namespace fw_update
{

namespace fs = std::filesystem;
namespace software = sdbusplus::xyz::openbmc_project::Software::server;
using InvalidArgument =
    sdbusplus::xyz::openbmc_project::Common::Error::InvalidArgument;
using Unavailable = sdbusplus::xyz::openbmc_project::Common::Error::Unavailable;

std::string UpdateManager::getSwId()
{
    return std::to_string(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

int UpdateManager::processPackage(const std::filesystem::path& packageFilePath)
{
    // If no devices discovered, take no action on the package.
    if (!descriptorMap.size())
    {
        return 0;
    }

    // If a firmware activation of a package is in progress, don't proceed with
    // package processing
    if (activation)
    {
        if (activation->activation() ==
            software::Activation::Activations::Activating)
        {
            error(
                "Activation of PLDM fw update package for version '{VERSION}' already in progress.",
                "VERSION", parser->pkgVersion);
            std::filesystem::remove(packageFilePath);
            return -1;
        }
        else
        {
            resetActivationState();
        }
    }

    package.open(packageFilePath,
                 std::ios::binary | std::ios::in | std::ios::ate);
    if (!package.good())
    {
        error(
            "Failed to open the PLDM fw update package file '{FILE}', error - {ERROR}.",
            "ERROR", errno, "FILE", packageFilePath);
        package.close();
        std::filesystem::remove(packageFilePath);
        return -1;
    }

    uintmax_t packageSize = package.tellg();

    auto swId = getSwId();
    objPath = swRootPath + swId;

    fwPackageFilePath = packageFilePath;

    try
    {
        processStream(package, packageSize);
        return 0;
    }
    catch (sdbusplus::exception_t& e)
    {
        error("Exception occurred while processing the package: {ERROR}",
              "ERROR", e);
        package.close();
        std::filesystem::remove(packageFilePath);
        return -1;
    }
    catch (const std::exception& e)
    {
        error("Exception occurred while processing the package: {ERROR}",
              "ERROR", e);
        package.close();
        std::filesystem::remove(packageFilePath);
        return -1;
    }
}

std::string UpdateManager::processFd(int fd)
{
    // The mapping stays valid after the D-Bus message closes fd
    struct stat sb{};
    if (fstat(fd, &sb) != 0)
    {
        error("Failed to stat the package file descriptor, error - {ERRNO}",
              "ERRNO", errno);
        throw Unavailable();
    }
    if (!S_ISREG(sb.st_mode))
    {
        error(
            "Package file descriptor is not a regular file, file mode - {MODE}",
            "MODE", lg2::hex, sb.st_mode);
        throw InvalidArgument();
    }
    if (sb.st_size <= 0)
    {
        error("Package image is empty");
        throw sdbusplus::error::xyz::openbmc_project::software::update::
            InvalidImage();
    }

    std::unique_ptr<pldm::utils::MMapHandler> map;
    try
    {
        map = std::make_unique<pldm::utils::MMapHandler>(fd);
    }
    catch (const std::exception& e)
    {
        error("Failed to map the package file descriptor, error - {ERROR}",
              "ERROR", e);
        throw Unavailable();
    }

    auto stream =
        std::make_unique<std::ispanstream>(map->getChars(), std::ios::binary);
    // If processStreamDefer throws, the locals unmap the package
    auto softwarePath = processStreamDefer(*stream, map->getSize());
    packageMap = std::move(map);
    packageStream = std::move(stream);
    return softwarePath;
}

std::string UpdateManager::processStreamDefer(std::istream& package,
                                              uintmax_t packageSize)
{
    auto swId = getSwId();
    objPath = swRootPath + swId;

    // If no devices discovered, take no action on the package.
    if (!descriptorMap.size())
    {
        error(
            "No devices discovered, cannot process the PLDM fw update package.");
        throw Unavailable();
    }

    updateDeferHandler = std::make_unique<sdeventplus::source::Defer>(
        event, [this, &package, packageSize](sdeventplus::source::EventBase&) {
            this->processStream(package, packageSize);
        });

    return objPath;
}

void UpdateManager::markPackageInvalid()
{
    activation = std::make_unique<Activation>(
        pldm::utils::DBusHandler::getBus(), objPath,
        software::Activation::Activations::Invalid, this);
    releasePackage();
}

void UpdateManager::processStream(std::istream& package, uintmax_t packageSize)
{
    startTime = std::chrono::steady_clock::now();
    if (packageSize < sizeof(pldm_package_header_information))
    {
        error(
            "PLDM fw update package length {SIZE} less than the length of the package header information '{PACKAGE_HEADER_INFO_SIZE}'.",
            "SIZE", packageSize, "PACKAGE_HEADER_INFO_SIZE",
            sizeof(pldm_package_header_information));
        markPackageInvalid();
        throw sdbusplus::error::xyz::openbmc_project::software::update::
            InvalidImage();
    }

    package.seekg(0);
    packageData.assign(packageSize, 0);
    package.read(reinterpret_cast<char*>(packageData.data()), packageSize);
    package.seekg(0);
    try
    {
        parser = pkg::PackageParser::parsePkgHeader(packageData);
    }
    catch (const std::exception& e)
    {
        error("Invalid PLDM package header, error - {ERROR}", "ERROR", e);
        markPackageInvalid();
        throw sdbusplus::error::xyz::openbmc_project::software::update::
            InvalidImage();
    }

    auto deviceUpdaterInfos = associatePkgToDevices(
        parser->getFwDeviceIDRecords(), parser->getDownstreamDeviceIDRecords(),
        descriptorMap, componentInfoMap, downstreamDescriptorMap,
        totalNumComponentUpdates);
    if (!deviceUpdaterInfos.size())
    {
        if (skippedEids.empty())
        {
            error(
                "No matching devices found with the PLDM firmware update package");
        }
        else
        {
            error(
                "All {COUNT} endpoints matching the PLDM firmware update package were skipped",
                "COUNT", skippedEids.size());
        }
        markPackageInvalid();
        throw sdbusplus::error::xyz::openbmc_project::software::update::
            Incompatible();
    }

    const auto& fwDeviceIDRecords = parser->getFwDeviceIDRecords();
    const auto& compImageInfos = parser->getComponentImageInfos();

    static constexpr uint32_t MAXIMUM_TRANSFER_SIZE = 4096;
    for (const auto& [eid, index] : deviceUpdaterInfos)
    {
        const auto& fwDeviceIDRecord = fwDeviceIDRecords[index];
        auto search = componentInfoMap.find(eid);
        // associatePkgToDevices only returns EIDs with non-empty comp info
        assert(search != componentInfoMap.end());
        const bool inserted =
            deviceUpdaterMap
                .emplace(eid, std::make_unique<DeviceUpdater>(
                                  eid, fwDeviceIDRecord, compImageInfos,
                                  search->second, MAXIMUM_TRANSFER_SIZE, this))
                .second;
        if (!inserted)
        {
            // Only one DeviceUpdater can drive an FD at a time, so the
            // components of the record we drop are never transferred.
            error(
                "Endpoint ID '{EID}' is matched by more than one device ID record, ignoring the record at offset '{OFFSET}'",
                "EID", eid, "OFFSET", index);
            totalNumComponentUpdates -=
                std::get<pkg::ApplicableComponents>(fwDeviceIDRecord).size();
        }
    }

    updateInProgress = true;
    activation = std::make_unique<Activation>(
        pldm::utils::DBusHandler::getBus(), objPath,
        software::Activation::Activations::Ready, this);
    activationProgress = std::make_unique<ActivationProgress>(
        pldm::utils::DBusHandler::getBus(), objPath);

#ifndef FW_UPDATE_INOTIFY_ENABLED
    activation->activation(software::Activation::Activations::Activating);
#endif
}

DeviceUpdaterInfos UpdateManager::associatePkgToDevices(
    const pkg::FirmwareDeviceIDRecords& fwDeviceIDRecords,
    const pkg::DownstreamDeviceIDRecords& downstreamDeviceIDRecords,
    const DescriptorMap& descriptorMap,
    const ComponentInfoMap& componentInfoMap,
    const DownstreamDescriptorMap& downstreamDescriptorMap,
    TotalComponentUpdates& totalNumComponentUpdates)
{
    DeviceUpdaterInfos deviceUpdaterInfos;

    std::unordered_map<eid, base::SortedDescriptors> sortedDescriptorMap;
    for (const auto& [eid, descriptors] : descriptorMap)
    {
        sortedDescriptorMap.emplace(
            eid,
            base::SortedDescriptors(descriptors.begin(), descriptors.end()));
    }

    for (size_t index = 0; index < fwDeviceIDRecords.size(); ++index)
    {
        const auto& recordDescriptors =
            std::get<base::Descriptors>(fwDeviceIDRecords[index]);
        const base::SortedDescriptors sortedRecordDescriptors(
            recordDescriptors.begin(), recordDescriptors.end());
        for (const auto& [eid, descriptors] : sortedDescriptorMap)
        {
            if (std::includes(descriptors.begin(), descriptors.end(),
                              sortedRecordDescriptors.begin(),
                              sortedRecordDescriptors.end()))
            {
                // Skip endpoints without usable GetFirmwareParameters data
                auto compInfoSearch = componentInfoMap.find(eid);
                if (compInfoSearch == componentInfoMap.end() ||
                    compInfoSearch->second.empty())
                {
                    // Log once per skipped endpoint per package
                    if (skippedEids.insert(eid).second)
                    {
                        error(
                            "Skipping endpoint ID {EID} matching the package: component info is missing or empty.",
                            "EID", eid);
                    }
                    continue;
                }
                deviceUpdaterInfos.emplace_back(std::make_pair(eid, index));
                const auto& applicableComponents =
                    std::get<pkg::ApplicableComponents>(
                        fwDeviceIDRecords[index]);
                totalNumComponentUpdates += applicableComponents.size();
            }
        }
    }

    // Downstream devices cannot be updated yet, they need the dedicated
    // PLDM_REQUEST_DOWNSTREAM_DEVICE_UPDATE flow. Report the records which
    // would apply, so that such a package does not silently do nothing.
    for (size_t index = 0; index < downstreamDeviceIDRecords.size(); ++index)
    {
        const auto& record =
            std::get<base::Descriptors>(downstreamDeviceIDRecords[index]);
        const base::SortedDescriptors recordDescriptors(record.begin(),
                                                        record.end());
        for (const auto& [eid, downstreamDeviceInfo] : downstreamDescriptorMap)
        {
            for (const auto& [downstreamDeviceIndex, descriptors] :
                 downstreamDeviceInfo)
            {
                const base::SortedDescriptors deviceDescriptors(
                    descriptors.begin(), descriptors.end());
                if (std::includes(
                        deviceDescriptors.begin(), deviceDescriptors.end(),
                        recordDescriptors.begin(), recordDescriptors.end()))
                {
                    warning(
                        "Skipping downstream device ID record '{INDEX}' which matched downstream device '{DOWNSTREAM_INDEX}' of endpoint ID '{EID}', downstream device update is not supported yet",
                        "INDEX", index, "DOWNSTREAM_INDEX",
                        downstreamDeviceIndex, "EID", eid);
                }
            }
        }
    }

    return deviceUpdaterInfos;
}

void UpdateManager::updateDeviceCompletion(mctp_eid_t eid, bool status)
{
    deviceUpdateCompletionMap.emplace(eid, status);
    if (deviceUpdateCompletionMap.size() == deviceUpdaterMap.size())
    {
        for (const auto& [eid, status] : deviceUpdateCompletionMap)
        {
            if (!status)
            {
                info("Firmware update failed on eid {EID}", "EID", eid);
                completeUpdate(false);
                return;
            }
        }

        // A skipped endpoint was not updated, so the package update failed
        if (!skippedEids.empty())
        {
            error(
                "Firmware update skipped {COUNT} endpoints matching the package",
                "COUNT", skippedEids.size());
            completeUpdate(false);
            return;
        }

        if (!postConditionPath.empty())
        {
            SystemdInterface::getInstance(pldm::utils::DBusHandler::getBus())
                .execute(
                    postConditionPath, conditionArg,
                    [this](bool conditionSuccess) {
                        if (!updateInProgress)
                        {
                            return;
                        }

                        if (!conditionSuccess)
                        {
                            error("Post-update condition failed for {PATH}",
                                  "PATH", postConditionPath);
                        }

                        completeUpdate(conditionSuccess);
                    });
            return;
        }

        completeUpdate(true);
    }
}

Response UpdateManager::handleRequest(mctp_eid_t eid, uint8_t command,
                                      const pldm_msg* request, size_t reqMsgLen)
{
    auto search = deviceUpdaterMap.find(eid);
    if (search == deviceUpdaterMap.end())
    {
        return responder::CmdHandler::ccOnlyResponse(
            request, PLDM_FWUP_COMMAND_NOT_EXPECTED);
    }

    return search->second->handleRequest(command, request, reqMsgLen);
}

void UpdateManager::activatePackage()
{
    if (!updateInProgress)
    {
        return;
    }

    if (!preConditionPath.empty())
    {
        SystemdInterface::getInstance(pldm::utils::DBusHandler::getBus())
            .execute(preConditionPath, conditionArg, [this](bool success) {
                if (!updateInProgress)
                {
                    return;
                }

                if (!success)
                {
                    error("Pre-update condition failed for {PATH}", "PATH",
                          preConditionPath);
                    completeUpdate(false);
                    return;
                }

                startFirmwareUpdate();
            });
        return;
    }

    startFirmwareUpdate();
}

void UpdateManager::startFirmwareUpdate()
{
    if (!updateInProgress)
    {
        return;
    }

    startTime = std::chrono::steady_clock::now();
    for (const auto& [eid, deviceUpdaterPtr] : deviceUpdaterMap)
    {
        deviceUpdaterPtr->startFwUpdateFlow();
    }
}

void UpdateManager::completeUpdate(bool status)
{
    if (!updateInProgress)
    {
        return;
    }

    updateInProgress = false;
    auto endTime = std::chrono::steady_clock::now();
    auto dur =
        std::chrono::duration<double, std::milli>(endTime - startTime).count();
    info("Firmware update time: {DURATION}ms", "DURATION", dur);

    // The update is finished, whether it succeeded or failed, so report full
    // progress as ItemUpdateManager does. The progress is set before the
    // activation state, which ends the update for a client such as bmcweb.
    activationProgress->progress(100);
    lastProgress = 100;
    activation->activation(status ? software::Activation::Activations::Active
                                  : software::Activation::Activations::Failed);

    if (taskCompletionCallback)
    {
        taskCompletionCallback();
    }

    // The completing DeviceUpdater may still be executing; release its
    // package from the event loop instead
    releaseDeferHandler = std::make_unique<sdeventplus::source::Defer>(
        event, [this](sdeventplus::source::EventBase&) {
            releaseDeferHandler.reset();
            releasePackage();
        });
}

void UpdateManager::resetActivationState()
{
    // Deferred work of the previous update must not touch the next package
    releaseDeferHandler.reset();
    updateDeferHandler.reset();
    updateInProgress = false;
    lastProgress = 0;
    activation.reset();
    activationProgress.reset();
    objPath.clear();
    releasePackage();
    totalNumComponentUpdates = 0;
}

void UpdateManager::releasePackage()
{
    deviceUpdaterMap.clear();
    deviceUpdateCompletionMap.clear();
    skippedEids.clear();
    // The component image views of the parser point into packageData, so the
    // parser has to be destroyed first.
    parser.reset();
    packageStream.reset();
    packageMap.reset();
    packageData.clear();
    packageData.shrink_to_fit();
    if (package.is_open())
    {
        package.close();
    }
    std::filesystem::remove(fwPackageFilePath);
}

void UpdateManager::updateActivationProgress()
{
    using mapEl = std::pair<const mctp_eid_t, std::unique_ptr<DeviceUpdater>>;
    auto min = std::ranges::min_element(
        deviceUpdaterMap, [](const mapEl& lhs, const mapEl& rhs) {
            return lhs.second->getProgress() < rhs.second->getProgress();
        });

    if (min == deviceUpdaterMap.end())
    {
        return;
    }

    uint8_t progress = min->second->getProgress();
    if (progress != lastProgress)
    {
        activationProgress->progress(progress);
        lastProgress = progress;
    }
}

} // namespace fw_update

} // namespace pldm
