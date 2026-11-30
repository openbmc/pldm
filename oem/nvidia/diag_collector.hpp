#pragma once

#include "common/types.hpp"
#include "diag_data.hpp"
#include "diag_event.hpp"
#include "platform-mc/state_effecter.hpp"

#include <libpldm/base.h>

#include <exec/async_scope.hpp>
#include <exec/task.hpp>
#include <sdbusplus/bus.hpp>
#include <sdbusplus/server/object.hpp>
#include <sdbusplus/timer.hpp>
#include <xyz/openbmc_project/Common/FilePath/server.hpp>
#include <xyz/openbmc_project/Common/Progress/server.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace pldm
{
namespace oem_nvidia
{

/** @brief OEM state set of the effecters which make a terminus send its
 *         diagnostic data as OEM events
 */
constexpr pdr::StateSetId diagDataStateSet = 0x8002;

/** @brief The state of diagDataStateSet which requests the diagnostic data */
constexpr uint8_t diagDataRequested = 1;

/** @brief How long a collection waits for the diagnostic events */
constexpr std::chrono::seconds diagDataTimeout{90};

/** @brief Base of the D-Bus paths of the collections */
constexpr auto diagDumpObjectPathBase = "/xyz/openbmc_project/pldm/dump";

/** @brief Base of the output directories of the collections */
constexpr auto diagDumpOutputDirBase = "/tmp/pldm/dump";

using ProgressIntf = sdbusplus::server::xyz::openbmc_project::common::Progress;
using FilePathIntf = sdbusplus::server::xyz::openbmc_project::common::FilePath;
using ProgressObject = sdbusplus::server::object_t<ProgressIntf, FilePathIntf>;

/** @brief Set one composite effecter to a state
 *
 *  @return coroutine return_value - PLDM completion code
 */
using SetStateEffecterFunc = std::function<exec::task<int>(
    const platform_mc::StateEffecterOffset& stateEffecter, uint8_t state)>;

/**
 * @class DiagCollector
 *
 * One collection of the diagnostic data of a terminus. It sets the
 * effecters which request the data, waits for the diagnostic events, writes
 * the decoded data and a report into its output directory, and reports its
 * status through Common.Progress, with the output directory in
 * Common.FilePath.
 */
class DiagCollector
{
  public:
    DiagCollector() = delete;
    DiagCollector(const DiagCollector&) = delete;
    DiagCollector& operator=(const DiagCollector&) = delete;
    DiagCollector(DiagCollector&&) = delete;
    DiagCollector& operator=(DiagCollector&&) = delete;
    ~DiagCollector();

    /** @brief Constructor
     *
     *  @param[in] bus - D-Bus to publish the collection on
     *  @param[in] objectPath - D-Bus object path of the collection
     *  @param[in] outputDir - directory to write the data into
     *  @param[in] device - name of the device the data is collected from
     *  @param[in] id - ID of the collection
     *  @param[in] tid - Terminus ID of the device
     *  @param[in] diagEvents - routes the diagnostic events of the terminus
     *  @param[in] timeout - how long to wait for the diagnostic events
     */
    DiagCollector(sdbusplus::bus_t& bus, const std::string& objectPath,
                  std::filesystem::path outputDir, std::string device,
                  uint32_t id, pldm_tid_t tid, DiagEvents& diagEvents,
                  std::chrono::seconds timeout);

    /** @brief Run the collection
     *
     *  Receives the diagnostic events of the terminus, then sets each
     *  composite effecter to diagDataRequested in turn. The collection ends
     *  when both events arrived, when setting an effecter failed, or when
     *  the timeout expires.
     *
     *  @param[in] stateEffecters - the composite effecters to set
     *  @param[in] setStateEffecter - sets one composite effecter
     *  @param[in] scope - scope to run the collection in
     *
     *  @return false when another collection runs on the terminus
     */
    bool start(std::vector<platform_mc::StateEffecterOffset> stateEffecters,
               SetStateEffecterFunc setStateEffecter, exec::async_scope& scope);

    /** @brief End the collection when the timeout expires */
    void expire();

    /** @brief The status of the collection */
    ProgressIntf::OperationStatus status() const
    {
        return progress.status();
    }

    /** @brief The output directory of the collection */
    const std::filesystem::path& getOutputDir() const
    {
        return outputDir;
    }

  private:
    /** @brief Set the effecters, then wait for the events which did not
     *         arrive yet
     */
    exec::task<void> run(
        std::vector<platform_mc::StateEffecterOffset> stateEffecters,
        SetStateEffecterFunc setStateEffecter);

    /** @brief Keep the payload of one diagnostic event */
    void receive(uint8_t eventClass, std::span<const uint8_t> payload);

    /** @brief Stop receiving events, write the data and set the status */
    void finish();

    /** @brief Write the combined data and the report
     *
     *  @return false when a file cannot be written
     */
    bool writeFiles();

    /** @brief Common.Progress and Common.FilePath of the collection */
    ProgressObject progress;

    /** @brief The directory the data is written into */
    std::filesystem::path outputDir;

    /** @brief Terminus ID of the device */
    pldm_tid_t tid;

    /** @brief Routes the diagnostic events of the terminus */
    DiagEvents& diagEvents;

    /** @brief How long to wait for the diagnostic events */
    std::chrono::seconds timeout;

    /** @brief Ends the collection when the events do not arrive */
    sdbusplus::Timer timer;

    /** @brief What the collection gathered */
    DiagCollection collection;

    /** @brief Whether the collection receives the events of the terminus */
    bool started = false;

    /** @brief Whether all effecters were set */
    bool triggered = false;

    /** @brief Whether the collection ended */
    bool finished = false;
};

} // namespace oem_nvidia
} // namespace pldm
