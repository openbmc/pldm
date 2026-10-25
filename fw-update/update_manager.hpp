#pragma once
#include "common/instance_id.hpp"
#include "common/types.hpp"
#include "common/utils.hpp"
#include "device_updater.hpp"
#include "fw-update/activation.hpp"
#include "fw-update/update.hpp"

#ifdef FW_UPDATE_INOTIFY_ENABLED
#include "fw-update/watch.hpp"
#endif
#include "package_parser.hpp"
#include "requester/handler.hpp"

#include <libpldm/base.h>

#include <sdbusplus/async.hpp>
#include <sdbusplus/server/object.hpp>
#include <xyz/openbmc_project/Software/Activation/server.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <spanstream>
#include <unordered_map>
#include <utility>

class PackageIntakeTest;
class UpdateManagerTest;

namespace pldm
{

namespace fw_update
{

using namespace sdeventplus;
using namespace sdeventplus::source;
using namespace pldm;

using DeviceIDRecordOffset = size_t;
using DeviceUpdaterInfo = std::pair<mctp_eid_t, DeviceIDRecordOffset>;
using DeviceUpdaterInfos = std::vector<DeviceUpdaterInfo>;
using TotalComponentUpdates = size_t;

/**
 * @brief The base class of the UpdateManager and the
 *        ItemBaseUpdateManager
 */
class UpdateManagerBase
{
  public:
    virtual ~UpdateManagerBase() = default;

    UpdateManagerBase() = delete;
    UpdateManagerBase(const UpdateManagerBase&) = delete;
    UpdateManagerBase(UpdateManagerBase&&) = delete;
    UpdateManagerBase& operator=(const UpdateManagerBase&) = delete;
    UpdateManagerBase& operator=(UpdateManagerBase&&) = delete;
    /** @brief Constructor
     *
     *  @param[in] event - PLDM daemon's main event loop
     *  @param[in] handler - PLDM request handler
     *  @param[in] instanceIdDb - Managing instance ID for PLDM requests
     */
    UpdateManagerBase(
        Event& event,
        pldm::requester::Handler<pldm::requester::Request>& handler,
        InstanceIdDb& instanceIdDb) :
        event(event), handler(handler), instanceIdDb(instanceIdDb)
    {}

    virtual void updateDeviceCompletion(mctp_eid_t eid, bool status) = 0;
    virtual void updateActivationProgress() = 0;
    virtual void activatePackage() = 0;
    virtual void resetActivationState() = 0;

    /** @brief Record the RequestedApplyTime for the current update
     *
     *  @param[in] applyTime - The apply time requested via StartUpdate
     */
    void setRequestedApplyTime(ApplyTimeIntf::RequestedApplyTimes applyTime)
    {
        requestedApplyTime = applyTime;
    }

    /** @brief Whether the current update requested Immediate apply time
     *
     *  @return true if the requested apply time is Immediate
     */
    bool isApplyTimeImmediate() const
    {
        return requestedApplyTime ==
               ApplyTimeIntf::RequestedApplyTimes::Immediate;
    }

    Event& event;               //!< reference to PLDM daemon's main event loop
    pldm::requester::Handler<pldm::requester::Request>& handler;
    InstanceIdDb& instanceIdDb; //!< reference to an InstanceIdDb

  protected:
    /** @brief RequestedApplyTime of the current update, from StartUpdate */
    ApplyTimeIntf::RequestedApplyTimes requestedApplyTime =
        ApplyTimeIntf::RequestedApplyTimes::OnReset;
};

class UpdateManager : public UpdateManagerBase
{
  public:
    UpdateManager() = delete;
    UpdateManager(const UpdateManager&) = delete;
    UpdateManager(UpdateManager&&) = delete;
    UpdateManager& operator=(const UpdateManager&) = delete;
    UpdateManager& operator=(UpdateManager&&) = delete;
    virtual ~UpdateManager() = default;

    explicit UpdateManager(
        Event& event,
        pldm::requester::Handler<pldm::requester::Request>& handler,
        InstanceIdDb& instanceIdDb, const DescriptorMap& descriptorMap,
        const ComponentInfoMap& componentInfoMap,
        const ConditionPaths& conditionPathPair = ConditionPaths{},
        const std::string& conditionArg = std::string{},
        std::function<void(mctp_eid_t)> deviceCompletionCallback = nullptr) :
        UpdateManagerBase(event, handler, instanceIdDb),
        descriptorMap(descriptorMap), componentInfoMap(componentInfoMap),
#ifdef FW_UPDATE_INOTIFY_ENABLED
        watch(event.get(),
              [this](const std::string& packageFilePath) {
                  // No StartUpdate caller on this path
                  setRequestedApplyTime(
                      ApplyTimeIntf::RequestedApplyTimes::OnReset);
                  return this->processPackage(
                      std::filesystem::path(packageFilePath));
              }),
#else
        updater(std::make_unique<Update>(pldm::utils::DBusHandler::getBus(),
                                         "/xyz/openbmc_project/software/pldm",
                                         this)),
#endif
        totalNumComponentUpdates(0), preConditionPath(conditionPathPair.first),
        postConditionPath(conditionPathPair.second), conditionArg(conditionArg),
        deviceCompletionCallback(std::move(deviceCompletionCallback))
    {}

    /** @brief Software objects of the components of an FD, named by the
     *         Software.Update events; none unless an inventory is kept
     */
    virtual ComponentTargets componentTargets(mctp_eid_t /*eid*/) const
    {
        return {};
    }

    /** @brief Handle PLDM request for the commands in the FW update
     *         specification
     *
     *  @param[in] eid - Remote MCTP Endpoint ID
     *  @param[in] command - PLDM command code
     *  @param[in] request - PLDM request message
     *  @param[in] requestLen - PLDM request message length
     *
     *  @return PLDM response message
     */
    virtual Response handleRequest(mctp_eid_t eid, uint8_t command,
                                   const pldm_msg* request, size_t reqMsgLen);

    int processPackage(const std::filesystem::path& packageFilePath);

    /** @brief Map the package behind a StartUpdate file descriptor and defer
     *         its processing
     *
     *  @param[in] fd - Package file descriptor owned by the caller
     *
     *  @return Object path of the created Software object as a string
     */
    std::string processFd(int fd);

    /** @brief Process the firmware update package
     *
     *  @param[in] packageStream - Stream of the firmware update package
     *  @param[in] packageSize - Size of the firmware update package
     *
     *  @return Object path of the created Software object
     */
    void processStream(std::istream& packageStream, uintmax_t packageSize);

    /** @brief Defers processing the package stream
     *
     *  @param[in] packageStream - Stream of the firmware update package
     *  @param[in] packageSize - Size of the firmware update package
     *
     *  @return Object path of the created Software object as a string
     */
    std::string processStreamDefer(std::istream& packageStream,
                                   uintmax_t packageSize);

    void updateDeviceCompletion(mctp_eid_t eid, bool status) override;

    void updateActivationProgress() override;

    /** @brief Callback function that will be invoked when the
     *         RequestedActivation will be set to active in the Activation
     *         interface
     */
    void activatePackage() override;

    void resetActivationState() override;

    /** @brief Associate firmware device ID records in the package to
     *         discovered devices, skipping endpoints whose component info
     *         is missing or empty and recording them in skippedEids
     *
     *  @param[in] fwDeviceIDRecords - Device ID records in the package
     *  @param[in] descriptorMap - Descriptors of the discovered devices
     *  @param[in] componentInfoMap - Component info of the discovered devices
     *  @param[out] totalNumComponentUpdates - Total component updates for the
     *                                         matched devices
     *
     *  @return Matched devices as pairs of EID and device ID record offset
     */
    DeviceUpdaterInfos associatePkgToDevices(
        const pkg::FirmwareDeviceIDRecords& fwDeviceIDRecords,
        const DescriptorMap& descriptorMap,
        const ComponentInfoMap& componentInfoMap,
        TotalComponentUpdates& totalNumComponentUpdates);

    /** @brief Generate a unique software ID based on current timestamp
     *
     *  @return String representation of the current timestamp in seconds
     */
    static std::string getSwId();

    const std::string swRootPath{"/xyz/openbmc_project/software/"};

    std::unique_ptr<Activation> activation;
    std::unique_ptr<ActivationProgress> activationProgress;

  private:
    /** @brief Marks the in-progress package activation as Invalid and
     *         releases the package. Used by processStream() before throwing
     *         on an unrecoverable package error.
     */
    void markPackageInvalid();

    /** @brief Starts firmware activation for all associated devices.
     */
    void startFirmwareUpdate();

    /** @brief Completes the update flow and sets final activation state.
     *
     *  @param[in] status - Overall update status, true on success
     */
    void completeUpdate(bool status);

    /** @brief Release the package and everything reading it: device
     *         updaters, parser, stream, mapping and the inotify
     *         package file. The Software object is left in place. */
    void releasePackage();

    /** @brief Device identifiers of the managed FDs */
    const DescriptorMap& descriptorMap;
    /** @brief Component information needed for the update of the managed FDs */
    const ComponentInfoMap& componentInfoMap;
#ifdef FW_UPDATE_INOTIFY_ENABLED
    Watch watch;
#else
    std::unique_ptr<Update> updater;
#endif

    std::string objPath;

    std::filesystem::path fwPackageFilePath;
    std::unique_ptr<pkg::PackageParser> parser;
    std::ifstream package;

    /** @brief Package handed over by StartUpdate: its read-only mapping and
     *         the stream the device updaters read. Declared before the
     *         updaters so it outlives them. */
    std::unique_ptr<pldm::utils::MMapHandler> packageMap;
    std::unique_ptr<std::ispanstream> packageStream;

    std::unordered_map<mctp_eid_t, std::unique_ptr<DeviceUpdater>>
        deviceUpdaterMap;
    std::unordered_map<mctp_eid_t, bool> deviceUpdateCompletionMap;
    /** @brief Endpoints matching the package but skipped for missing or empty
     *         component info
     */
    std::set<mctp_eid_t> skippedEids;

    /** @brief Total number of component updates to calculate the progress of
     *         the Firmware activation
     */
    size_t totalNumComponentUpdates;

    decltype(std::chrono::steady_clock::now()) startTime;
    std::unique_ptr<sdeventplus::source::Defer> updateDeferHandler;
    std::unique_ptr<sdeventplus::source::Defer> releaseDeferHandler;

    std::string preConditionPath;
    std::string postConditionPath;
    std::string conditionArg;
    /** @brief Called once per completed EID, including failures, after device
     *         cleanup. Starts asynchronous inventory refresh; no call is made
     *         for failures before any device participates.
     */
    std::function<void(mctp_eid_t)> deviceCompletionCallback;
    bool updateInProgress = false;

    /** @brief The last progress that was calculated. Used to avoid spamming
     * dbus
     *
     */
    uint8_t lastProgress = 0;

    friend class ::PackageIntakeTest;
    friend class ::UpdateManagerTest;
};

} // namespace fw_update

} // namespace pldm
