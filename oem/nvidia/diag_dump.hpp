#pragma once

#include "diag_collector.hpp"
#include "diag_event.hpp"

#include <libpldm/base.h>

#include <exec/async_scope.hpp>
#include <exec/task.hpp>
#include <sdbusplus/bus.hpp>
#include <sdbusplus/server/object.hpp>
#include <xyz/openbmc_project/Dump/Create/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace pldm
{
namespace platform_mc
{
class Manager;
}

namespace oem_nvidia
{

using DumpCreateIntf = sdbusplus::server::xyz::openbmc_project::dump::Create;

/**
 * @class DiagDump
 *
 * xyz.openbmc_project.Dump.Create on the D-Bus object of an entity whose
 * state effecters use diagDataStateSet.
 */
class DiagDump : public sdbusplus::server::object_t<DumpCreateIntf>
{
  public:
    using CreateFunc = std::function<sdbusplus::object_path()>;

    /** @brief Constructor
     *
     *  @param[in] bus - D-Bus to publish the object on
     *  @param[in] path - D-Bus object path of the entity
     *  @param[in] create - starts a collection and returns its path
     */
    DiagDump(sdbusplus::bus_t& bus, const std::string& path,
             CreateFunc create) :
        sdbusplus::server::object_t<DumpCreateIntf>(bus, path.c_str()),
        create(std::move(create))
    {}

    sdbusplus::object_path createDump(
        std::map<std::string, std::variant<std::string, uint64_t>>) override
    {
        return create();
    }

  private:
    /** @brief Starts a collection and returns its path */
    CreateFunc create;
};

/**
 * @class DiagDumps
 *
 * Publishes DiagDump on each entity whose state effecters use
 * diagDataStateSet, and runs the collections requested through it.
 */
class DiagDumps
{
  public:
    DiagDumps() = delete;
    DiagDumps(const DiagDumps&) = delete;
    DiagDumps& operator=(const DiagDumps&) = delete;
    DiagDumps(DiagDumps&&) = delete;
    DiagDumps& operator=(DiagDumps&&) = delete;
    ~DiagDumps() = default;

    /** @brief Constructor
     *
     *  @param[in] manager - Platform Manager
     *  @param[in] diagEvents - routes the diagnostic events
     */
    DiagDumps(platform_mc::Manager& manager, DiagEvents& diagEvents) :
        manager(manager), diagEvents(diagEvents)
    {}

    /** @brief Publish DiagDump on the entities of a terminus whose state
     *         effecters use diagDataStateSet, polled for each terminus
     *
     *  @param[in] tid - Terminus ID
     *  @return coroutine return_value - PLDM_SUCCESS
     */
    exec::task<int> addDumps(pldm_tid_t tid);

  private:
    /** @brief Start a collection on an entity
     *
     *  @param[in] entityPath - D-Bus object path of the entity
     *
     *  @return the D-Bus object path of the collection
     */
    sdbusplus::object_path createDump(const std::string& entityPath);

    /** @brief The composite effecters of a terminus which use
     *         diagDataStateSet and control an entity
     */
    std::vector<platform_mc::StateEffecterOffset> findEntityEffecters(
        pldm_tid_t tid, const std::string& entityPath);

    /** @brief Platform Manager */
    platform_mc::Manager& manager;

    /** @brief Routes the diagnostic events */
    DiagEvents& diagEvents;

    /** @brief The terminus of each entity with a DiagDump */
    std::map<std::string, pldm_tid_t> entityTids;

    /** @brief DiagDump of each entity */
    std::map<std::string, std::unique_ptr<DiagDump>> dumps;

    /** @brief The last collection of each entity */
    std::map<std::string, std::unique_ptr<DiagCollector>> collectors;

    /** @brief The collections in flight */
    exec::async_scope scope;

    /** @brief ID of the next collection */
    uint32_t nextId = 1;
};

} // namespace oem_nvidia
} // namespace pldm
