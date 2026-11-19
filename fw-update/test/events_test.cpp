// Verifies that every generator commits its event with the expected name and
// metadata, against a stand-in for the phosphor-logging service.
//
// The stand-in serves its bus from a thread of its own, so the test thread
// blocks in the commit while the service thread answers it. A context is
// stopped from inside its own event loop, so one service runs for the whole
// binary and is left running at exit rather than being stopped per test.
#include "fw-update/aggregate_update_manager.hpp"
#include "fw-update/events.hpp"
#include "fw-update/update_manager.hpp"
#include "test/test_instance_id.hpp"
#include "test_package.hpp"

#include <sdbusplus/async.hpp>
#include <xyz/openbmc_project/Logging/Create/aserver.hpp>
#include <xyz/openbmc_project/Logging/Entry/aserver.hpp>
#include <xyz/openbmc_project/Software/Update/event.hpp>

#include <array>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace events = pldm::fw_update::events;
namespace fw = pldm::fw_update;

class TestEventServer;
class TestEventEntry;

using EventServerIntf =
    sdbusplus::aserver::xyz::openbmc_project::logging::Create<TestEventServer>;
using EventEntryIntf =
    sdbusplus::aserver::xyz::openbmc_project::logging::Entry<TestEventEntry>;

namespace error_intf = sdbusplus::error::xyz::openbmc_project::software::Update;
namespace event_intf = sdbusplus::event::xyz::openbmc_project::software::Update;

using AdditionalData = std::map<std::string, std::string>;

/** @brief A log entry created by the stand-in logging service */
class TestEventEntry : public EventEntryIntf
{
  public:
    TestEventEntry(sdbusplus::async::context& ctx, const char* path) :
        EventEntryIntf(ctx, path)
    {}

    static auto method_call(get_entry_t)
        -> sdbusplus::async::task<get_entry_t::return_type>
    {
        get_entry_t::return_type fd = 0;
        co_return fd;
    }
};

/** @brief Stands in for phosphor-logging, recording what was committed */
class TestEventServer : public EventServerIntf
{
  public:
    TestEventServer(sdbusplus::async::context& ctx, const char* path) :
        EventServerIntf(ctx, path), ctx(ctx)
    {}

    auto method_call(create_t, auto message, auto /*severity*/,
                     auto additionalData)
        -> sdbusplus::async::task<create_t::return_type>
    {
        static int count = 0;
        auto path =
            std::format("/xyz/openbmc_project/logging/entry/Test{}", ++count);
        {
            std::lock_guard<std::mutex> lock(mutex);
            commits.emplace_back(
                std::string(message),
                AdditionalData(additionalData.begin(), additionalData.end()));
        }
        entries.emplace_back(
            std::make_unique<TestEventEntry>(ctx, path.c_str()));

        co_return sdbusplus::object_path(path);
    }

    auto method_call(create_with_ffdc_files_t, auto, auto, auto, auto)
        -> sdbusplus::async::task<create_with_ffdc_files_t::return_type>
    {
        co_return sdbusplus::object_path{};
    }

    /** @brief Forget the events committed by the previous test */
    void clear()
    {
        std::lock_guard<std::mutex> lock(mutex);
        commits.clear();
    }

    /** @brief The name and metadata of every event committed so far */
    auto committed() -> std::vector<std::pair<std::string, AdditionalData>>
    {
        std::lock_guard<std::mutex> lock(mutex);
        return commits;
    }

  private:
    sdbusplus::async::context& ctx;
    std::mutex mutex;
    std::vector<std::pair<std::string, AdditionalData>> commits;
    std::vector<std::unique_ptr<TestEventEntry>> entries;
};

/** @brief The stand-in logging service, running for the whole test binary */
class LoggingService
{
  public:
    static constexpr auto serviceName = "xyz.openbmc_project.Logging";
    static constexpr auto loggingPath = "/xyz/openbmc_project/logging";

    static auto instance() -> TestEventServer&
    {
        /* Deliberately leaked: ~context() throws when the context was not
           shut down, and a context only observes request_stop() from inside
           its own loop, which a synchronous commit never enters. */
        static auto* self = new LoggingService();
        return self->server;
    }

  private:
    LoggingService() : server(ctx, loggingPath), manager(ctx, loggingPath)
    {
        ctx.request_name(serviceName);
        std::thread([this] { ctx.run(); }).detach();
    }

    sdbusplus::async::context ctx;
    TestEventServer server;
    sdbusplus::server::manager_t manager;
};

class EventsTest : public testing::Test
{
  protected:
    static constexpr auto targetPath =
        "/xyz/openbmc_project/software/Harma_MB_CPLD_1737054000";
    static constexpr auto imageIdentifier = "FW_v1.0";

    void SetUp() override
    {
        eventServer.clear();
    }

    /** @brief Assert that exactly one event was committed, naming the target
     *
     *  @param[in] eventName - errName of the event expected
     *  @param[in] image - ImageIdentifier expected in the metadata
     */
    void expectOneCommit(std::string_view eventName, const std::string& image)
    {
        auto commits = eventServer.committed();
        ASSERT_EQ(commits.size(), 1);
        EXPECT_EQ(commits[0].first, eventName);
        EXPECT_EQ(commits[0].second.at("TARGET_NAME"), targetPath);
        EXPECT_EQ(commits[0].second.at("IMAGE_IDENTIFIER"), image);
    }

    TestEventServer& eventServer = LoggingService::instance();
};

TEST_F(EventsTest, CommitsTargetDetermined)
{
    events::generateTargetDetermined(sdbusplus::object_path(targetPath),
                                     imageIdentifier);
    expectOneCommit(event_intf::TargetDetermined::errName, imageIdentifier);
}

TEST_F(EventsTest, CommitsTransferringToComponent)
{
    events::generateTransferringToComponent(sdbusplus::object_path(targetPath),
                                            imageIdentifier);
    expectOneCommit(event_intf::TransferringToComponent::errName,
                    imageIdentifier);
}

TEST_F(EventsTest, CommitsVerifyingAtComponent)
{
    events::generateVerifyingAtComponent(sdbusplus::object_path(targetPath),
                                         imageIdentifier);
    expectOneCommit(event_intf::VerifyingAtComponent::errName, imageIdentifier);
}

TEST_F(EventsTest, CommitsInstallingOnComponent)
{
    events::generateInstallingOnComponent(sdbusplus::object_path(targetPath),
                                          imageIdentifier);
    expectOneCommit(event_intf::InstallingOnComponent::errName,
                    imageIdentifier);
}

TEST_F(EventsTest, CommitsUpdateSuccessful)
{
    events::generateUpdateSuccessful(sdbusplus::object_path(targetPath),
                                     imageIdentifier);
    expectOneCommit(event_intf::UpdateSuccessful::errName, imageIdentifier);
}

TEST_F(EventsTest, CommitsVerificationFailed)
{
    events::generateVerificationFailed(sdbusplus::object_path(targetPath),
                                       imageIdentifier);
    expectOneCommit(error_intf::VerificationFailed::errName, imageIdentifier);
}

TEST_F(EventsTest, CommitsTransferFailed)
{
    events::generateTransferFailed(sdbusplus::object_path(targetPath),
                                   imageIdentifier);
    expectOneCommit(error_intf::TransferFailed::errName, imageIdentifier);
}

TEST_F(EventsTest, CommitsActivateFailed)
{
    events::generateActivateFailed(sdbusplus::object_path(targetPath),
                                   imageIdentifier);
    expectOneCommit(error_intf::ActivateFailed::errName, imageIdentifier);
}

TEST_F(EventsTest, CommitsUpdateNotApplicable)
{
    events::generateUpdateNotApplicable(sdbusplus::object_path(targetPath),
                                        imageIdentifier);
    expectOneCommit(error_intf::UpdateNotApplicable::errName, imageIdentifier);
}

// A failure detected before the package header is parsed has no version to
// report, so the image identifier is committed empty rather than omitted.
TEST_F(EventsTest, CommitsFailureWithoutImageIdentifier)
{
    events::generateVerificationFailed(sdbusplus::object_path(targetPath), {});
    expectOneCommit(error_intf::VerificationFailed::errName, "");
}

// Every component of a package can fail the same way, so a repeated failure
// is committed each time rather than being suppressed.
TEST_F(EventsTest, CommitsRepeatedFailureEachTime)
{
    events::generateActivateFailed(sdbusplus::object_path(targetPath),
                                   imageIdentifier);
    events::generateActivateFailed(sdbusplus::object_path(targetPath),
                                   imageIdentifier);

    auto commits = eventServer.committed();
    ASSERT_EQ(commits.size(), 2);
    EXPECT_EQ(commits[0].first, error_intf::ActivateFailed::errName);
    EXPECT_EQ(commits[1].first, error_intf::ActivateFailed::errName);
}

// An update that names no software object, as the package path does, reports
// nothing rather than committing an event with an empty target.
TEST_F(EventsTest, CommitsNothingWithoutATarget)
{
    events::generateTargetDetermined(std::nullopt, imageIdentifier);
    events::generateTransferFailed(std::nullopt, imageIdentifier);
    events::generateUpdateSuccessful(std::nullopt, imageIdentifier);

    EXPECT_TRUE(eventServer.committed().empty());
}

// Keep the updater alive after completion so these tests can inspect the
// committed events independently of the update manager's cleanup policy.
class EventUpdateManager : public fw::UpdateManagerBase
{
  public:
    using UpdateManagerBase::UpdateManagerBase;
    void updateDeviceCompletion(mctp_eid_t, bool status) override
    {
        completed = status;
    }
    void updateActivationProgress() override {}
    void activatePackage() override {}
    void resetActivationState() override {}
    std::optional<bool> completed;
};

class ComponentEventsTest : public EventsTest
{
  protected:
    ComponentEventsTest() :
        event(sdeventplus::Event::get_default()),
        handler(nullptr, event, instanceIdDb, false, std::chrono::seconds(1), 2,
                std::chrono::milliseconds(100)),
        manager(event, handler, instanceIdDb)
    {}

    void expectCommit(size_t index, std::string_view name,
                      fw::CompIdentifier component, const std::string& version)
    {
        const auto commits = eventServer.committed();
        ASSERT_LT(index, commits.size());
        EXPECT_EQ(commits[index].first, name);
        EXPECT_EQ(commits[index].second.at("TARGET_NAME"),
                  targets.at(component).str);
        EXPECT_EQ(commits[index].second.at("IMAGE_IDENTIFIER"), version);
    }

    void completeComponent(fw::DeviceUpdater& updater)
    {
        const std::array<uint8_t, 12> accepted{
            0, PLDM_FWUP, PLDM_UPDATE_COMPONENT, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        ASSERT_TRUE(updater.updateComponent(
            eid, reinterpret_cast<const pldm_msg*>(accepted.data()),
            accepted.size() - sizeof(pldm_msg_hdr)));
        const std::array<uint8_t, 11> dataRequest{
            0x80, PLDM_FWUP, PLDM_REQUEST_FIRMWARE_DATA, 0, 0, 0, 0, 0, 2,
            0,    0};
        auto response = updater.requestFwData(
            reinterpret_cast<const pldm_msg*>(dataRequest.data()), 8);
        ASSERT_EQ(response.at(sizeof(pldm_msg_hdr)), PLDM_SUCCESS);
        const std::array<uint8_t, 4> transfer{
            0x80, PLDM_FWUP, PLDM_TRANSFER_COMPLETE,
            PLDM_FWUP_TRANSFER_SUCCESS};
        response = updater.transferComplete(
            reinterpret_cast<const pldm_msg*>(transfer.data()), 1);
        ASSERT_EQ(response.at(sizeof(pldm_msg_hdr)), PLDM_SUCCESS);
        const std::array<uint8_t, 4> verify{
            0x80, PLDM_FWUP, PLDM_VERIFY_COMPLETE, PLDM_FWUP_VERIFY_SUCCESS};
        response = updater.verifyComplete(
            reinterpret_cast<const pldm_msg*>(verify.data()), 1);
        ASSERT_EQ(response.at(sizeof(pldm_msg_hdr)), PLDM_SUCCESS);
        const std::array<uint8_t, 6> apply{
            0x80, PLDM_FWUP, PLDM_APPLY_COMPLETE, PLDM_FWUP_APPLY_SUCCESS,
            0,    0};
        response = updater.applyComplete(
            reinterpret_cast<const pldm_msg*>(apply.data()), 3);
        ASSERT_EQ(response.at(sizeof(pldm_msg_hdr)), PLDM_SUCCESS);
        // The post-apply status check moves on to the next component.
        const std::array<uint8_t, 14> status{
            0,
            PLDM_FWUP,
            PLDM_GET_STATUS,
            PLDM_SUCCESS,
            PLDM_FD_STATE_READY_XFER,
            PLDM_FD_STATE_APPLY,
            PLDM_FD_IDLE_LEARN_COMPONENTS_READ_XFER,
            PLDM_FD_AUX_STATE_IN_PROGRESS_OR_SUCCESS,
            100,
            0,
            0,
            0,
            0,
            0};
        updater.handleApplyState(
            eid, reinterpret_cast<const pldm_msg*>(status.data()),
            status.size() - sizeof(pldm_msg_hdr));
    }

    void activate(fw::DeviceUpdater& updater, uint8_t completion = PLDM_SUCCESS)
    {
        const std::array<uint8_t, 6> response{
            0, PLDM_FWUP, PLDM_ACTIVATE_FIRMWARE, completion, 0, 0};
        updater.activateFirmware(
            eid, reinterpret_cast<const pldm_msg*>(response.data()), 3);
    }

    static constexpr mctp_eid_t eid = 16;
    sdeventplus::Event event;
    TestInstanceIdDb instanceIdDb;
    pldm::requester::Handler<pldm::requester::Request> handler;
    EventUpdateManager manager;
    std::istringstream package{std::string(1024, 'x')};
    fw::pkg::FirmwareDeviceIDRecord record{0, {0, 1}, "device-version", {}, {}};
    fw::pkg::ComponentImageInfos images{
        {10, 100, 0xffffffff, 0, 0, 0, 512, "first-version"},
        {10, 200, 0xffffffff, 0, 0, 512, 512, "second-version"}};
    // Automatic activation: nothing awaits activation after the update
    fw::ComponentInfo componentInfo{
        {{10, 100}, fw::CompInfo{1, 1 << PLDM_ACTIVATION_AUTOMATIC}},
        {{10, 200}, fw::CompInfo{2, 1 << PLDM_ACTIVATION_AUTOMATIC}}};
    fw::ComponentTargets targets{
        {100,
         sdbusplus::object_path("/xyz/openbmc_project/software/component100")},
        {200,
         sdbusplus::object_path("/xyz/openbmc_project/software/component200")}};
};

TEST_F(ComponentEventsTest, ReportsEachComponentsStagesAndSuccess)
{
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, targets);
    completeComponent(updater);
    completeComponent(updater);
    activate(updater);
    ASSERT_EQ(eventServer.committed().size(), 10);
    EXPECT_EQ(manager.completed, true);
    expectCommit(0, event_intf::TargetDetermined::errName, 100,
                 "first-version");
    expectCommit(1, event_intf::TargetDetermined::errName, 200,
                 "second-version");
    for (size_t i = 0; i < 2; ++i)
    {
        const auto component = i ? 200 : 100;
        const auto version = i ? "second-version" : "first-version";
        expectCommit(2 + i * 3, event_intf::TransferringToComponent::errName,
                     component, version);
        expectCommit(3 + i * 3, event_intf::VerifyingAtComponent::errName,
                     component, version);
        expectCommit(4 + i * 3, event_intf::InstallingOnComponent::errName,
                     component, version);
        expectCommit(8 + i, event_intf::UpdateSuccessful::errName, component,
                     version);
    }
}

TEST_F(ComponentEventsTest, SelectedSecondComponentHasNoSiblingEvents)
{
    std::get<fw::pkg::ApplicableComponents>(record) = {1};
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, targets);
    completeComponent(updater);
    activate(updater);
    const auto commits = eventServer.committed();
    ASSERT_EQ(commits.size(), 5);
    for (const auto& [name, data] : commits)
    {
        EXPECT_EQ(data.at("TARGET_NAME"), targets.at(200).str);
        EXPECT_EQ(data.at("IMAGE_IDENTIFIER"), "second-version");
    }
    expectCommit(0, event_intf::TargetDetermined::errName, 200,
                 "second-version");
    expectCommit(4, event_intf::UpdateSuccessful::errName, 200,
                 "second-version");
}

TEST_F(ComponentEventsTest, ActivationFailureNamesOnlyAppliedComponents)
{
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, targets);
    completeComponent(updater);
    eventServer.clear();
    activate(updater, PLDM_ERROR);
    ASSERT_EQ(eventServer.committed().size(), 1);
    expectCommit(0, error_intf::ActivateFailed::errName, 100, "first-version");
    EXPECT_EQ(manager.completed, false);
}

TEST_F(ComponentEventsTest, SkippedComponentDoesNotReportSuccess)
{
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, targets);
    completeComponent(updater);
    eventServer.clear();
    const std::array<uint8_t, 12> rejected{
        0,
        PLDM_FWUP,
        PLDM_UPDATE_COMPONENT,
        0,
        PLDM_CCR_COMP_CANNOT_BE_UPDATED,
        2,
        0,
        0,
        0,
        0,
        0,
        0};
    ASSERT_TRUE(updater.updateComponent(
        eid, reinterpret_cast<const pldm_msg*>(rejected.data()), 9));
    activate(updater);
    ASSERT_EQ(eventServer.committed().size(), 2);
    expectCommit(0, error_intf::UpdateNotApplicable::errName, 200,
                 "second-version");
    expectCommit(1, event_intf::UpdateSuccessful::errName, 100,
                 "first-version");
}

TEST_F(ComponentEventsTest, PendingComponentAwaitsActivation)
{
    componentInfo = {
        {{10, 100}, fw::CompInfo{1, 1 << PLDM_ACTIVATION_AUTOMATIC}},
        {{10, 200}, fw::CompInfo{2, 1 << PLDM_ACTIVATION_SYSTEM_REBOOT}}};
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, targets);
    completeComponent(updater);
    completeComponent(updater);
    eventServer.clear();
    activate(updater);
    ASSERT_EQ(eventServer.committed().size(), 3);
    expectCommit(0, event_intf::UpdateSuccessful::errName, 100,
                 "first-version");
    expectCommit(1, event_intf::UpdateSuccessful::errName, 200,
                 "second-version");
    expectCommit(2, event_intf::AwaitToActivate::errName, 200,
                 "second-version");
}

TEST_F(ComponentEventsTest, SelfContainedActivationLeavesOthersPending)
{
    componentInfo = {
        {{10, 100}, fw::CompInfo{1, 1 << PLDM_ACTIVATION_SELF_CONTAINED}},
        {{10, 200}, fw::CompInfo{2, 1 << PLDM_ACTIVATION_SYSTEM_REBOOT}}};
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, targets);
    completeComponent(updater);
    completeComponent(updater);
    eventServer.clear();
    updater.selfContainedActivationRequested = true;
    updater.completeUpdate(fw::DeviceUpdater::ActivationResult::Succeeded);
    ASSERT_EQ(eventServer.committed().size(), 3);
    expectCommit(2, event_intf::AwaitToActivate::errName, 200,
                 "second-version");
}

TEST_F(ComponentEventsTest, MissingInventoryDoesNotFallBackToDevice)
{
    auto available = targets;
    available.erase(200);
    fw::DeviceUpdater updater(eid, package, record, images, componentInfo, 512,
                              &manager, available);
    ASSERT_EQ(eventServer.committed().size(), 1);
    expectCommit(0, event_intf::TargetDetermined::errName, 100,
                 "first-version");
}

class BundleEventsTest : public ComponentEventsTest
{
  protected:
    void checkBundle(uint8_t applicable, size_t expectedComponents)
    {
        const auto bytes = fw::test::twoComponentPackage(applicable);
        std::istringstream stream(std::string(bytes.begin(), bytes.end()));
        const fw::base::Descriptors descriptors{
            {PLDM_FWUP_UUID,
             std::vector<uint8_t>{0x16, 0x20, 0x23, 0xC9, 0x3E, 0xC5, 0x41,
                                  0x15, 0x95, 0xF4, 0x48, 0x70, 0x1D, 0x49,
                                  0xD6, 0x75}}};
        const fw::DescriptorMap deviceDescriptors{{16, descriptors},
                                                  {17, descriptors}};
        const fw::ComponentInfoMap components{{16, componentInfo},
                                              {17, componentInfo}};
        fw::AggregateUpdateManager aggregate(event, handler, instanceIdDb,
                                             deviceDescriptors, components);
        std::map<std::string, std::string> expected;
        for (mctp_eid_t endpoint : {16, 17})
        {
            // Create the same inventory-backed managers that discovery creates,
            // including the device object which must not receive these events.
            for (fw::CompIdentifier component : {0, 100, 200})
            {
                aggregate.createUpdateManager(
                    {endpoint, component}, descriptors, componentInfo,
                    std::format(
                        "/xyz/openbmc_project/software/eid{}_component{}",
                        endpoint, component),
                    "sw", {}, {}, nullptr);
            }
            const auto paths = aggregate.componentTargets(endpoint);
            expected.emplace(paths.at(100).str, "VersionString3");
            if (applicable & 2)
            {
                expected.emplace(paths.at(200).str, "VersionString4");
            }
        }
        aggregate.processStreamDefer(stream, bytes.size());
        event.run(std::nullopt);
        const auto commits = eventServer.committed();
        ASSERT_EQ(commits.size(), expectedComponents);
        for (const auto& [name, data] : commits)
        {
            EXPECT_EQ(name, event_intf::TargetDetermined::errName);
            auto target = expected.find(data.at("TARGET_NAME"));
            ASSERT_NE(target, expected.end());
            EXPECT_EQ(data.at("IMAGE_IDENTIFIER"), target->second);
            expected.erase(target); // Also reject duplicates
        }
        EXPECT_TRUE(expected.empty());

        // The ongoing device-stage events must retain the endpoint's component
        // identity, not just the initial TargetDetermined messages.
        const std::array<uint8_t, 4> transfer{
            0x80, PLDM_FWUP, PLDM_TRANSFER_COMPLETE,
            PLDM_FWUP_TRANSFER_SUCCESS};
        aggregate.handleRequest(
            17, PLDM_TRANSFER_COMPLETE,
            reinterpret_cast<const pldm_msg*>(transfer.data()), 1);
        const auto after = eventServer.committed();
        ASSERT_EQ(after.size(), expectedComponents + 1);
        EXPECT_EQ(after.back().first,
                  event_intf::VerifyingAtComponent::errName);
        EXPECT_EQ(after.back().second.at("TARGET_NAME"),
                  aggregate.componentTargets(17).at(100).str);
        EXPECT_EQ(after.back().second.at("IMAGE_IDENTIFIER"), "VersionString3");
    }
};

TEST_F(BundleEventsTest, ReportsComponentsOnBothEndpoints)
{
    checkBundle(3, 4);
}

TEST_F(BundleEventsTest, OmitsImagesOutsideTheApplicableBitmap)
{
    checkBundle(1, 2);
}
