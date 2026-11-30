#include "diag_dump.hpp"

#include "platform-mc/manager.hpp"

#include <phosphor-logging/lg2.hpp>
#include <xyz/openbmc_project/Common/error.hpp>

#include <filesystem>

PHOSPHOR_LOG2_USING;

namespace pldm
{
namespace oem_nvidia
{

exec::task<int> DiagDumps::addDumps(pldm_tid_t tid)
{
    for (const auto& stateEffecter :
         manager.findStateEffecters(tid, diagDataStateSet))
    {
        auto path = manager.getEntityInventoryPath(
            tid, stateEffecter.effecter->getEntityKey());
        if (path.empty())
        {
            continue;
        }

        entityTids[path] = tid;
        if (dumps.contains(path))
        {
            continue;
        }

        try
        {
            dumps.emplace(path, std::make_unique<DiagDump>(
                                    utils::DBusHandler::getBus(), path,
                                    [this, path] { return createDump(path); }));
            info("Terminus ID {TID}: Added diagnostic data dump on {PATH}.",
                 "TID", tid, "PATH", path);
        }
        catch (const sdbusplus::exception_t& e)
        {
            error(
                "Terminus ID {TID}: Failed to add diagnostic data dump on {PATH}, error - {ERROR}.",
                "TID", tid, "PATH", path, "ERROR", e);
        }
    }

    co_return PLDM_SUCCESS;
}

std::vector<platform_mc::StateEffecterOffset> DiagDumps::findEntityEffecters(
    pldm_tid_t tid, const std::string& entityPath)
{
    auto stateEffecters = manager.findStateEffecters(tid, diagDataStateSet);
    std::erase_if(stateEffecters, [&](const auto& stateEffecter) {
        return manager.getEntityInventoryPath(
                   tid, stateEffecter.effecter->getEntityKey()) != entityPath;
    });
    return stateEffecters;
}

sdbusplus::object_path DiagDumps::createDump(const std::string& entityPath)
{
    using namespace sdbusplus::xyz::openbmc_project::Common::Error;

    auto tid = entityTids.at(entityPath);
    auto last = collectors.find(entityPath);
    if (diagEvents.isCollecting(tid) ||
        (last != collectors.end() &&
         last->second->status() == ProgressIntf::OperationStatus::InProgress))
    {
        error(
            "Terminus ID {TID}: Reject diagnostic data dump on {PATH} - a collection is running on the terminus.",
            "TID", tid, "PATH", entityPath);
        throw Unavailable();
    }

    auto stateEffecters = findEntityEffecters(tid, entityPath);
    if (stateEffecters.empty() || !manager.getAvailableState(tid))
    {
        error(
            "Terminus ID {TID}: Reject diagnostic data dump on {PATH} - the terminus is not reachable.",
            "TID", tid, "PATH", entityPath);
        throw NotAllowed();
    }

    /* Keep only the last collection of the entity */
    if (last != collectors.end())
    {
        std::error_code ec;
        std::filesystem::remove_all(last->second->getOutputDir(), ec);
        collectors.erase(last);
    }

    auto id = nextId++;
    auto objectPath =
        sdbusplus::object_path(diagDumpObjectPathBase) / std::to_string(id);
    auto collector = std::make_unique<DiagCollector>(
        utils::DBusHandler::getBus(), objectPath.str,
        std::filesystem::path(diagDumpOutputDirBase) / std::to_string(id),
        sdbusplus::object_path(entityPath).filename(), id, tid, diagEvents,
        diagDataTimeout);

    info(
        "Terminus ID {TID}: Start diagnostic data collection {COLLECTION} on {PATH}.",
        "TID", tid, "COLLECTION", id, "PATH", entityPath);

    if (!collector->start(
            std::move(stateEffecters),
            [this](const platform_mc::StateEffecterOffset& stateEffecter,
                   uint8_t state) {
                return manager.setStateEffecterState(stateEffecter, state);
            },
            scope))
    {
        throw Unavailable();
    }
    collectors.emplace(entityPath, std::move(collector));

    return objectPath;
}

} // namespace oem_nvidia
} // namespace pldm
