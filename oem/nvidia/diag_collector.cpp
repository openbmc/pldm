#include "diag_collector.hpp"

#include <phosphor-logging/lg2.hpp>

#include <algorithm>
#include <format>
#include <fstream>

PHOSPHOR_LOG2_USING;

namespace pldm
{
namespace oem_nvidia
{

namespace
{

using OperationStatus = ProgressIntf::OperationStatus;

std::string formatTime(std::chrono::system_clock::time_point time)
{
    return std::format("{:%FT%TZ}",
                       std::chrono::floor<std::chrono::seconds>(time));
}

uint64_t toMicroseconds(std::chrono::system_clock::time_point time)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               time.time_since_epoch())
        .count();
}

} // namespace

DiagCollector::DiagCollector(
    sdbusplus::bus_t& bus, const std::string& objectPath,
    std::filesystem::path outputDir, std::string device, uint32_t id,
    pldm_tid_t tid, DiagEvents& diagEvents, std::chrono::seconds timeout) :
    progress(bus, objectPath.c_str(), ProgressObject::action::defer_emit),
    outputDir(std::move(outputDir)), tid(tid), diagEvents(diagEvents),
    timeout(timeout), timer([this] { expire(); }),
    collection{std::move(device), id, {}, {}, {}, std::nullopt, std::nullopt}
{
    auto now = std::chrono::system_clock::now();
    collection.startTime = formatTime(now);
    progress.status(OperationStatus::InProgress, true);
    progress.startTime(toMicroseconds(now), true);
    progress.path(this->outputDir.string(), true);
    progress.emit_object_added();
}

DiagCollector::~DiagCollector()
{
    if (started && !finished)
    {
        diagEvents.stopCollection(tid);
    }
}

bool DiagCollector::start(
    std::vector<platform_mc::StateEffecterOffset> stateEffecters,
    SetStateEffecterFunc setStateEffecter, exec::async_scope& scope)
{
    if (!diagEvents.startCollection(
            tid, [this](uint8_t eventClass, std::span<const uint8_t> payload) {
                receive(eventClass, payload);
            }))
    {
        return false;
    }
    started = true;

    scope.spawn(run(std::move(stateEffecters), std::move(setStateEffecter)),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));
    return true;
}

exec::task<void> DiagCollector::run(
    std::vector<platform_mc::StateEffecterOffset> stateEffecters,
    SetStateEffecterFunc setStateEffecter)
{
    bool failed = false;
    for (const auto& stateEffecter : stateEffecters)
    {
        auto rc = co_await setStateEffecter(stateEffecter, diagDataRequested);
        collection.triggers.emplace_back(
            stateEffecter.effecter->getEffecterId(), stateEffecter.offset, rc);
        if (rc != PLDM_SUCCESS)
        {
            error(
                "Terminus ID {TID}: Failed to set effecter offset {OFFSET} of state effecter {ID} for collection {COLLECTION}, completion code {CC}.",
                "TID", tid, "OFFSET", stateEffecter.offset, "ID",
                stateEffecter.effecter->getEffecterId(), "COLLECTION",
                collection.id, "CC", rc);
            failed = true;
            break;
        }
    }

    triggered = true;
    if (failed || (collection.errorCounters && collection.pcieTelemetry))
    {
        finish();
        co_return;
    }

    if (!finished)
    {
        timer.start(timeout);
    }
}

void DiagCollector::receive(uint8_t eventClass,
                            std::span<const uint8_t> payload)
{
    DiagEvent event{std::vector<uint8_t>(payload.begin(), payload.end()),
                    formatTime(std::chrono::system_clock::now())};
    if (eventClass == errorCounterEventClass)
    {
        collection.errorCounters = std::move(event);
    }
    else if (eventClass == pcieTelemetryEventClass)
    {
        collection.pcieTelemetry = std::move(event);
    }

    if (triggered && collection.errorCounters && collection.pcieTelemetry)
    {
        finish();
    }
}

void DiagCollector::expire()
{
    if (!finished)
    {
        info(
            "Terminus ID {TID}: Collection {COLLECTION} timed out waiting for the diagnostic events.",
            "TID", tid, "COLLECTION", collection.id);
    }
    finish();
}

void DiagCollector::finish()
{
    if (finished)
    {
        return;
    }
    finished = true;
    if (timer.isRunning())
    {
        timer.stop();
    }
    diagEvents.stopCollection(tid);

    auto now = std::chrono::system_clock::now();
    collection.endTime = formatTime(now);

    bool triggerFailed = std::ranges::any_of(
        collection.triggers, [](const DiagTrigger& trigger) {
            return trigger.completionCode != PLDM_SUCCESS;
        });
    bool received = collection.errorCounters || collection.pcieTelemetry;
    bool written = writeFiles();

    auto status = (!triggerFailed && received && written)
                      ? OperationStatus::Completed
                      : OperationStatus::Failed;
    progress.completedTime(toMicroseconds(now));
    progress.status(status);

    info(
        "Terminus ID {TID}: Collection {COLLECTION} of {DEVICE} ended: {STATUS}.",
        "TID", tid, "COLLECTION", collection.id, "DEVICE", collection.device,
        "STATUS", ProgressIntf::convertOperationStatusToString(status));
}

bool DiagCollector::writeFiles()
{
    try
    {
        std::filesystem::create_directories(outputDir);

        std::ofstream dump(outputDir / diagDumpFileName(collection.id));
        dump << createCombinedDump(collection).dump(2) << '\n';

        std::ofstream report(outputDir / executionReportFileName);
        report << createExecutionReport(collection);

        if (!dump || !report)
        {
            error(
                "Failed to write the files of collection {COLLECTION} into {DIR}.",
                "COLLECTION", collection.id, "DIR", outputDir.string());
            return false;
        }
    }
    catch (const std::exception& e)
    {
        error(
            "Failed to write the files of collection {COLLECTION} into {DIR}, error - {ERROR}.",
            "COLLECTION", collection.id, "DIR", outputDir.string(), "ERROR",
            e.what());
        return false;
    }

    return true;
}

} // namespace oem_nvidia
} // namespace pldm
