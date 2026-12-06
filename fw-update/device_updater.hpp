#pragma once

#include "common/types.hpp"

#include <libpldm/base.h>
#include <linux/mctp.h>

#include <sdbusplus/message/native_types.hpp>
#include <sdbusplus/timer.hpp>
#include <sdeventplus/event.hpp>
#include <sdeventplus/source/event.hpp>

#include <chrono>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

class DeviceUpdaterTest;

namespace pldm
{

namespace fw_update
{

/** @brief Update status of a component in the firmware update package
 *
 *  Failed: the component update failed, or the firmware device declined the
 *          component for a reason that is treated as a failure.
 *  Accepted: the firmware device accepted the component for update. This is
 *            set optimistically once the component can be updated, before
 *            the transfer, verification and apply steps have completed.
 */
enum class ComponentUpdateStatus
{
    Failed,
    Accepted,
};

/** @brief Type alias for component update status tracking
 *         Maps component index to its update status
 */
using ComponentUpdateStatusMap = std::map<size_t, ComponentUpdateStatus>;

class UpdateManagerBase;

/** @class UpdateProgress
 *
 *  Attempts to provide accurate reporting of firmware update progress
 *  Called at the various phases of firmware update.
 *  A single UpdateProgress object represents a component of a pldm package
 */
class UpdateProgress
{
  public:
    /** @brief an enum to define the different states of progress
     *
     */
    enum class state
    {
        Update,
        Verify,
        Apply,
    };

    /** @brief Construct an UpdateProgress object given to the total component
     * size
     *
     * @param[in] totalSize the size in bytes of a component for a given device
     */
    explicit UpdateProgress(uint32_t totalSize);
    ~UpdateProgress() = default;
    UpdateProgress& operator=(UpdateProgress&&) = default;
    UpdateProgress& operator=(const UpdateProgress&) = delete;
    UpdateProgress(UpdateProgress&&) = default;
    UpdateProgress(const UpdateProgress&) = delete;

    /** @brief Called when switching between phases of firmware update
     *
     * @param[in] newState the state that we are entering. See
     * UpdateProgress::state
     * @return true on success, false on failure
     */
    void updateState(state newState);

    /** @brief called when servicing RequestFirmwareData commands
     *
     * @param[in] amountUpdated the length of firmware transmitted, in bytes
     * @return nothing if the amount was counted, otherwise the error message
     */
    [[nodiscard]] std::expected<void, std::string_view> reportFwUpdate(
        uint32_t amountUpdated);

    /** @brief get the progress as a percentage of this component
     *
     * @return the progress of this component as an int in [0-100]
     */
    uint8_t getProgress() const;

    /** @brief get the total size of the firmware component in bytes
     *
     * @return the total number of bytes for the component
     */
    uint32_t getTotalSize() const;

  private:
    /**
     * @brief progress of firmware update in percentage [0-100]
     */
    uint8_t progress;

    /**
     * @brief the total size in bytes of this component
     */
    uint32_t totalSize;
    /**
     * @brief the total number of bytes sent
     */
    uint32_t totalUpdated;
    /**
     * @brief the current state of update for this component
     */
    state currentState;
};

/** @class DeviceUpdater
 *
 *  DeviceUpdater orchestrates the firmware update of the firmware device and
 *  updates the UpdateManager about the status once it is complete.
 */
class DeviceUpdater
{
  public:
    DeviceUpdater() = delete;
    DeviceUpdater(const DeviceUpdater&) = delete;
    DeviceUpdater(DeviceUpdater&&) = delete;
    DeviceUpdater& operator=(const DeviceUpdater&) = delete;
    DeviceUpdater& operator=(DeviceUpdater&&) = delete;
    ~DeviceUpdater() = default;

    /** @brief Constructor
     *
     *  @param[in] eid - Endpoint ID of the firmware device
     *  @param[in] package - File stream for firmware update package
     *  @param[in] fwDeviceIDRecord - FirmwareDeviceIDRecord in the fw update
     *                                package that matches this firmware device
     *  @param[in] compImageInfos - Component image information for all the
     *                              components in the fw update package
     *  @param[in] compInfo - Component info for the components in this FD
     *                        derived from GetFirmwareParameters response
     *  @param[in] maxTransferSize - Maximum size in bytes of the variable
     *                               payload allowed to be requested by the FD
     *  @param[in] updateManager - To update the status of fw update of the
     *                             device
     *  @param[in] pkgVersion - PackageVersionString of the fw update package,
     *                          naming the image in the Software.Update events
     *  @param[in] targetPath - Software object the Software.Update events
     *                          report against, nullopt to report none
     */
    explicit DeviceUpdater(
        mctp_eid_t eid, std::istream& package,
        const pkg::FirmwareDeviceIDRecord& fwDeviceIDRecord,
        const pkg::ComponentImageInfos& compImageInfos,
        const ComponentInfo& compInfo, uint32_t maxTransferSize,
        UpdateManagerBase* updateManager, std::string_view pkgVersion = {},
        std::optional<sdbusplus::object_path> targetPath = std::nullopt);

    /** @brief Get the progress of updating this device as percentage
     *
     * Goes through each component for this device and calculates
     *   the percentage we are through the update process
     *
     * @return The percentage as an int [0-100], 0 is no progress, 100 is done.
     */
    uint8_t getProgress() const;

    /** @brief Start the firmware update flow for the FD
     *
     *  To start the update flow RequestUpdate command is sent to the FD.
     *
     */
    void startFwUpdateFlow();

    /** @brief Handler for RequestUpdate command response
     *
     *  The response of the RequestUpdate is processed and if the response
     *  is success, send PassComponentTable request to FD.
     *
     *  @param[in] eid - Remote MCTP endpoint
     *  @param[in] response - PLDM response message
     *  @param[in] respMsgLen - Response message length
     */
    void requestUpdate(mctp_eid_t eid, const pldm_msg* response,
                       size_t respMsgLen);

    /** @brief Handler for PassComponentTable command response
     *
     *  The response of the PassComponentTable is processed. If the response
     *  indicates component can be updated, continue with either a) or b).
     *
     *  a. Send PassComponentTable request for the next component if
     *     applicable
     *  b. UpdateComponent command to request updating a specific
     *     firmware component
     *
     *  If the response indicates component may be updateable, continue
     *  based on the policy in DeviceUpdateOptionFlags.
     *
     *  @param[in] eid - Remote MCTP endpoint
     *  @param[in] response - PLDM response message
     *  @param[in] respMsgLen - Response message length
     *
     *  @return true if the update can continue, false if the response could
     *          not be handled, in which case the caller abandons the update
     */
    bool passCompTable(mctp_eid_t eid, const pldm_msg* response,
                       size_t respMsgLen);

    /** @brief Handler for UpdateComponent command response
     *
     *  The response of the UpdateComponent is processed and will wait for
     *  FD to request the firmware data.
     *
     *  A component the firmware device declines is not a failure to handle
     *  the response: the update moves on to the next component.
     *
     *  @param[in] eid - Remote MCTP endpoint
     *  @param[in] response - PLDM response message
     *  @param[in] respMsgLen - Response message length
     *
     *  @return true if the update can continue, false if the response could
     *          not be handled, in which case the caller abandons the update
     */
    bool updateComponent(mctp_eid_t eid, const pldm_msg* response,
                         size_t respMsgLen);

    /** @brief Handle a request sent by the firmware device during the update
     *
     *  @param[in] command - PLDM command of the request
     *  @param[in] request - Request message
     *  @param[in] payloadLength - Request message payload length
     *  @return Response - PLDM Response message
     */
    Response handleRequest(uint8_t command, const pldm_msg* request,
                           size_t payloadLength);

    /** @brief Handler for RequestFirmwareData request
     *
     *  @param[in] request - Request message
     *  @param[in] payload_length - Request message payload length
     *  @return Response - PLDM Response message
     */
    Response requestFwData(const pldm_msg* request, size_t payloadLength);

    /** @brief Handler for TransferComplete request
     *
     *  @param[in] request - Request message
     *  @param[in] payload_length - Request message payload length
     *  @return Response - PLDM Response message
     */
    Response transferComplete(const pldm_msg* request, size_t payloadLength);

    /** @brief Handler for VerifyComplete request
     *
     *  @param[in] request - Request message
     *  @param[in] payload_length - Request message payload length
     *  @return Response - PLDM Response message
     */
    Response verifyComplete(const pldm_msg* request, size_t payloadLength);

    /** @brief Handler for ApplyComplete request
     *
     *  @param[in] request - Request message
     *  @param[in] payload_length - Request message payload length
     *  @return Response - PLDM Response message
     */
    Response applyComplete(const pldm_msg* request, size_t payloadLength);

    /** @brief Handler for ActivateFirmware command response
     *
     *  The response of the ActivateFirmware is processed and will update the
     *  UpdateManager with the completion of the firmware update.
     *
     *  @param[in] eid - Remote MCTP endpoint
     *  @param[in] response - PLDM response message
     *  @param[in] respMsgLen - Response message length
     */
    void activateFirmware(mctp_eid_t eid, const pldm_msg* response,
                          size_t respMsgLen);
    /**
     * @brief Handler for CancelUpdateComponent command response
     *
     * @param[in] eid - Remote MCTP endpoint
     * @param[in] response - PLDM Response message
     * @param[in] respMsgLen - Response message length
     */
    void cancelUpdateComponent(mctp_eid_t eid, const pldm_msg* response,
                               size_t respMsgLen);

    /**
     * @brief Handler for CancelUpdate command response
     *
     *  CancelUpdate is sent to take the firmware device out of update mode
     *  when the update is abandoned after the device entered update mode: no
     *  component was updated, each one having been declined by the device or
     *  having failed to update, or a PassComponentTable or UpdateComponent
     *  response could not be handled. The device completion is reported here
     *  as a failure, whatever the CancelUpdate response.
     *
     * @param[in] eid - Remote MCTP endpoint
     * @param[in] response - PLDM Response message
     * @param[in] respMsgLen - Response message length
     */
    void cancelUpdate(mctp_eid_t eid, const pldm_msg* response,
                      size_t respMsgLen);

  private:
    /** @brief Send PassComponentTable command request
     *
     *  @param[in] compOffset - component offset in compImageInfos
     */
    void sendPassCompTableRequest(size_t offset);

    /** @brief Send UpdateComponent command request
     *
     *  @param[in] compOffset - component offset in compImageInfos
     */
    void sendUpdateComponentRequest(size_t offset);

    /** @brief Send ActivateFirmware command request */
    void sendActivateFirmwareRequest();

    /**
     * @brief Send cancel update component request
     */
    void sendCancelUpdateComponentRequest();

    /**
     * @brief Send CancelUpdate request so that the firmware device exits update
     *        mode when the update is abandoned
     */
    void sendCancelUpdateRequest();

    /**
     * @brief Record the current component as failed and send CancelUpdate
     *
     *  The single place that abandons the update after the firmware device has
     *  entered update mode: when a PassComponentTable or UpdateComponent
     *  response cannot be handled (called once by the caller of those
     *  handlers, so their error paths only need to return false), and when no
     *  component was updated. The device completion is reported when the
     *  CancelUpdate response is received.
     */
    void failAndCancelUpdate();

    /**
     * @brief Report the update as failed before the firmware device entered
     *        update mode, when RequestUpdate could not be sent
     */
    void reportUpdateFailed();

    /**
     * @brief Cancel the current component after it failed or its firmware
     *        device stopped responding, with CancelUpdateComponent
     */
    void cancelComponentUpdate();

    /**
     * @brief Create a timer to handle RequestFirmwareData timeout (UA_T2)
     */
    void createRequestFwDataTimer();

    /**
     * @brief The firmware device did not send RequestFirmwareData in time:
     *        fail the component and cancel it with CancelUpdateComponent
     */
    void reqFwDataTimedOut();

    /**
     * @brief Start the Complete Commands Timeout (UA_T6) for the
     *        VerifyComplete or ApplyComplete the firmware device sends next
     *
     *  @param[in] command - The request the firmware device sends next
     */
    void startCompletionTimer(uint8_t command);

    /**
     * @brief Whether a request of the firmware device is a retry of the
     *        TransferComplete, VerifyComplete or ApplyComplete request that
     *        was handled last
     *
     *  The firmware device retries the request with the same instance ID
     *  when it does not get the response in time (DSP0240 8.3). The
     *  request was already acted upon and must not be handled again.
     *
     *  @param[in] command - PLDM firmware update command of the request
     *  @param[in] request - Request message
     *
     *  @return true if the request is a retry
     */
    bool isRetriedRequest(uint8_t command, const pldm_msg* request) const;

    /** @brief Response handler for a request of this updater that drops
     *         the response once the updater is gone. A released updater can
     *         still have a request outstanding, for example the
     *         CancelUpdateComponent sent after a failed transfer.
     *         A bool handler returning false abandons the update only if
     *         the updater is still alive after handling the response.
     *
     *  @param[in] method - the member function handling the response
     *
     *  @return handler to register with the requester
     */
    template <typename Result>
    auto guarded(Result (DeviceUpdater::*method)(mctp_eid_t, const pldm_msg*,
                                                 size_t))
    {
        static_assert(std::is_same_v<Result, void> ||
                      std::is_same_v<Result, bool>);
        return [this, method, alive = std::weak_ptr(aliveToken)](
                   mctp_eid_t eid, const pldm_msg* response,
                   size_t respMsgLen) {
            if (alive.expired())
            {
                return;
            }
            if constexpr (std::is_same_v<Result, bool>)
            {
                const bool handled = (this->*method)(eid, response, respMsgLen);
                if (!handled && !alive.expired())
                {
                    failAndCancelUpdate();
                }
            }
            else
            {
                (this->*method)(eid, response, respMsgLen);
            }
        };
    }

    /** @brief Endpoint ID of the firmware device */
    mctp_eid_t eid;

    /** @brief File stream for firmware update package */
    std::istream& package;

    /** @brief FirmwareDeviceIDRecord in the fw update package that matches this
     *         firmware device
     */
    const pkg::FirmwareDeviceIDRecord& fwDeviceIDRecord;

    /** @brief Component image information for all the components in the fw
     *         update package
     */
    const pkg::ComponentImageInfos& compImageInfos;

    /** @brief Component info for the components in this FD derived from
     *         GetFirmwareParameters response
     */
    const ComponentInfo compInfo;

    /** @brief Maximum size in bytes of the variable payload to be requested by
     *         the FD via RequestFirmwareData command
     */
    uint32_t maxTransferSize;

    /** @brief To update the status of fw update of the FD */
    UpdateManagerBase* updateManager;

    /** @brief PackageVersionString naming the image in the reported events */
    std::string pkgVersion;

    /** @brief Software object the reported events name as their target */
    std::optional<sdbusplus::object_path> targetPath;

    /** @brief Component index is used to track the current component being
     *         updated if multiple components are applicable for the FD.
     *         It is also used to keep track of the next component in
     *         PassComponentTable
     */
    size_t componentIndex = 0;

    /** @brief To send a PLDM request after the current command handling */
    std::unique_ptr<sdeventplus::source::Defer> pldmRequest;

    /** @brief The last request received from the firmware device, tracked to
     *         recognise a retry of it (DSP0240 8.3.1)
     */
    struct LastRequest
    {
        uint8_t command;
        uint8_t instanceId;
        std::chrono::steady_clock::time_point received;
        /** @brief The request was acted upon and answered with SUCCESS */
        bool handled;
    };
    std::optional<LastRequest> lastRequest;

    /**
     * @brief Map to hold component update status. True - success, False -
     *        cancelled
     */
    ComponentUpdateStatusMap componentUpdateStatus;

    /**
     * @brief Timeout in seconds for the UA to cancel the component update if no
     * command is received from the FD during component image transfer stage
     *
     */
    static constexpr int updateTimeoutSeconds = 60;

    /**
     * @brief Timer to handle RequestFirmwareData timeout(UA_T2)
     *
     */
    std::unique_ptr<sdbusplus::Timer> reqFwDataTimer;

    /**
     * @brief Time the firmware device has for its next RequestFirmwareData:
     *        UA_T2, plus EstimatedTimeBeforeSendingRequestFirmwareData from
     *        the UpdateComponent response before the first one
     */
    std::chrono::seconds reqFwDataTimeout{updateTimeoutSeconds};

    /**
     * @brief Complete Commands Timeout (UA_T6, DSP0267 Table 2): time the
     *        firmware device has to send VerifyComplete after
     *        TransferComplete, and ApplyComplete after VerifyComplete. The
     *        update agent does not poll GetStatus, so UA_T6 is used as the
     *        upper bound of these waits.
     */
    static constexpr int completionTimeoutSeconds = 600;

    /** @brief Timer for the wait for VerifyComplete or ApplyComplete */
    std::unique_ptr<sdbusplus::Timer> completionTimer;
    /**
     * @brief a list of UpdateProgress objects, one for each firmware component
     *         applicable to this device
     */
    std::vector<UpdateProgress> progress;

    /** @brief Expires with this non-copyable, non-movable updater */
    struct LifetimeToken
    {};
    std::shared_ptr<LifetimeToken> aliveToken =
        std::make_shared<LifetimeToken>();

    friend class ::DeviceUpdaterTest;
    /**
     * @brief Whether this device has gone through application. Needed because
     *        UpdateProgress handles each component but application happens at
     *        the device level
     */
    bool activationComplete;

    /** @brief A component of this device failed and was canceled */
    bool componentFailed = false;
};

} // namespace fw_update

} // namespace pldm
