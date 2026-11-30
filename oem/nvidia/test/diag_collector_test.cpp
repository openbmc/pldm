#include "common/utils.hpp"
#include "oem/nvidia/diag_collector.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;
using OperationStatus = ProgressIntf::OperationStatus;
using pldm::platform_mc::StateEffecterOffset;

namespace
{

constexpr pldm_tid_t tid = 1;

std::shared_ptr<pldm::platform_mc::StateEffecter> makeEffecter(
    uint16_t effecterId)
{
    auto info = std::make_shared<pldm::platform_mc::StateEffecterInfo>();
    info->pdr.effecter_id = effecterId;
    info->pdr.composite_effecter_count = 1;
    info->componentInfo.emplace_back(diagDataStateSet,
                                     pldm::pdr::PossibleStates{0, 1});
    return std::make_shared<pldm::platform_mc::StateEffecter>(
        tid, std::move(info), nullptr);
}

std::vector<uint8_t> makeEvent(size_t payloadSize)
{
    std::vector<uint8_t> event{0x01, 0x00,
                               static_cast<uint8_t>(payloadSize & 0xff),
                               static_cast<uint8_t>(payloadSize >> 8)};
    event.resize(diagEventHeaderSize + payloadSize, 0);
    return event;
}

exec::task<int> completeWith(int completionCode)
{
    co_return completionCode;
}

nlohmann::json readJson(const std::filesystem::path& path)
{
    std::ifstream file(path);
    return nlohmann::json::parse(file);
}

std::string readText(const std::filesystem::path& path)
{
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
}

} // namespace

class DiagCollectorTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        char dirTemplate[] = "/tmp/diag_collector_test.XXXXXX";
        ASSERT_NE(nullptr, mkdtemp(dirTemplate));
        baseDir = dirTemplate;
        outputDir = baseDir / "3";

        collector = std::make_unique<DiagCollector>(
            pldm::utils::DBusHandler::getBus(),
            "/xyz/openbmc_project/pldm/dump/test", outputDir, "CPU_0", 3, tid,
            diagEvents, std::chrono::seconds(90));
    }

    void TearDown() override
    {
        collector.reset();
        std::filesystem::remove_all(baseDir);
    }

    /** @brief Start the collection on two effecters, each set with the
     *         completion code which is next in completionCodes
     */
    bool start()
    {
        return collector->start(
            {{makeEffecter(10), 0}, {makeEffecter(11), 0}},
            [this](const StateEffecterOffset& stateEffecter, uint8_t state) {
                sets.emplace_back(stateEffecter.effecter->getEffecterId(),
                                  stateEffecter.offset, state);
                if (onSet)
                {
                    onSet();
                }
                auto rc = completionCodes.empty() ? PLDM_SUCCESS
                                                  : completionCodes.front();
                if (!completionCodes.empty())
                {
                    completionCodes.erase(completionCodes.begin());
                }
                return completeWith(rc);
            },
            scope);
    }

    void sendEvent(uint8_t eventClass, size_t payloadSize)
    {
        auto event = makeEvent(payloadSize);
        diagEvents.handleEvent(tid, eventClass, event.data(), event.size());
    }

    nlohmann::json metadata()
    {
        return readJson(
            outputDir / diagDumpFileName(3))["cpu_diagnostic_dump"]["metadata"];
    }

    DiagEvents diagEvents;
    exec::async_scope scope;
    std::filesystem::path baseDir;
    std::filesystem::path outputDir;
    std::unique_ptr<DiagCollector> collector;
    std::vector<std::tuple<uint16_t, uint8_t, uint8_t>> sets;
    std::vector<int> completionCodes;
    std::function<void()> onSet;
};

TEST_F(DiagCollectorTest, setsEveryEffecterThenCompletes)
{
    ASSERT_TRUE(start());

    using Set = std::tuple<uint16_t, uint8_t, uint8_t>;
    EXPECT_EQ((std::vector<Set>{{10, 0, diagDataRequested},
                                {11, 0, diagDataRequested}}),
              sets);
    EXPECT_EQ(OperationStatus::InProgress, collector->status());
    EXPECT_TRUE(diagEvents.isCollecting(tid));

    sendEvent(errorCounterEventClass, errorCounterPayloadSize);
    EXPECT_EQ(OperationStatus::InProgress, collector->status());

    sendEvent(pcieTelemetryEventClass,
              pcieTelemetryHeaderSize + pcieHostBridgeRecordSize);
    EXPECT_EQ(OperationStatus::Completed, collector->status());
    EXPECT_FALSE(diagEvents.isCollecting(tid));

    auto meta = metadata();
    EXPECT_EQ("complete", meta["collection_status"]);
    EXPECT_EQ("CPU_0", meta["device"]);
    EXPECT_TRUE(std::filesystem::exists(outputDir / executionReportFileName));
}

TEST_F(DiagCollectorTest, eventsBeforeLastEffecterComplete)
{
    onSet = [this] {
        if (sets.size() == 2)
        {
            sendEvent(errorCounterEventClass, errorCounterPayloadSize);
            sendEvent(pcieTelemetryEventClass, pcieTelemetryHeaderSize);
        }
    };

    ASSERT_TRUE(start());

    EXPECT_EQ(OperationStatus::Completed, collector->status());
    EXPECT_EQ("complete", metadata()["collection_status"]);
}

TEST_F(DiagCollectorTest, missingEventCompletesOnTimeout)
{
    ASSERT_TRUE(start());
    sendEvent(pcieTelemetryEventClass, pcieTelemetryHeaderSize);

    collector->expire();

    EXPECT_EQ(OperationStatus::Completed, collector->status());
    EXPECT_FALSE(diagEvents.isCollecting(tid));
    auto meta = metadata();
    EXPECT_EQ("partial", meta["collection_status"]);
    EXPECT_EQ(nlohmann::json({"cper_error_counters"}), meta["missing_events"]);
}

TEST_F(DiagCollectorTest, noEventFailsOnTimeout)
{
    ASSERT_TRUE(start());

    collector->expire();

    EXPECT_EQ(OperationStatus::Failed, collector->status());
    EXPECT_EQ("failed", metadata()["collection_status"]);
    auto report = readText(outputDir / executionReportFileName);
    EXPECT_NE(std::string::npos,
              report.find("cper_error_counters (event class 0xF0): "
                          "not received"));
}

TEST_F(DiagCollectorTest, failedEffecterFailsCollection)
{
    completionCodes = {PLDM_ERROR_NOT_READY};

    ASSERT_TRUE(start());

    /* The second effecter is not set once the first one fails */
    ASSERT_EQ(1, sets.size());
    EXPECT_EQ(OperationStatus::Failed, collector->status());
    EXPECT_FALSE(diagEvents.isCollecting(tid));
    auto report = readText(outputDir / executionReportFileName);
    EXPECT_NE(std::string::npos,
              report.find("Set effecter 10 offset 0: completion code 0x03"));
}

TEST_F(DiagCollectorTest, eventAfterEndIsDropped)
{
    ASSERT_TRUE(start());
    collector->expire();
    ASSERT_EQ(OperationStatus::Failed, collector->status());

    sendEvent(errorCounterEventClass, errorCounterPayloadSize);

    EXPECT_EQ(OperationStatus::Failed, collector->status());
    EXPECT_EQ(0, metadata()["events_received"]);
}

TEST_F(DiagCollectorTest, rejectsBusyTerminus)
{
    ASSERT_TRUE(diagEvents.startCollection(
        tid, [](uint8_t, std::span<const uint8_t>) {}));

    EXPECT_FALSE(start());
    EXPECT_TRUE(sets.empty());
}
