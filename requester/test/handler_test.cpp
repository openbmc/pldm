#include "common/instance_id.hpp"
#include "common/start_lifetime_as.hpp"
#include "common/types.hpp"
#include "common/utils.hpp"
#include "mock_request.hpp"
#include "requester/handler.hpp"
#include "test/test_instance_id.hpp"

#include <libpldm/base.h>
#include <libpldm/transport.h>

#include <sdbusplus/async.hpp>

#include <deque>
#include <memory>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace pldm::requester;
using namespace std::chrono;

using ::testing::AtLeast;
using ::testing::Between;
using ::testing::Exactly;
using ::testing::NiceMock;
using ::testing::Return;

class HandlerTest : public testing::Test
{
  protected:
    HandlerTest() : event(sdeventplus::Event::get_default()), instanceIdDb() {}

    int fd = 0;
    mctp_eid_t eid = 0;
    PldmTransport* pldmTransport = nullptr;
    sdeventplus::Event event;
    TestInstanceIdDb instanceIdDb;

    /** @brief This function runs the sd_event_run in a loop till all the events
     *         in the testcase are dispatched and exits when there are no events
     *         for the timeout time.
     *
     *  @param[in] timeout - maximum time to wait for an event
     */
    void waitEventExpiry(milliseconds timeout)
    {
        while (1)
        {
            auto sleepTime = duration_cast<microseconds>(timeout);
            // Returns 0 on timeout
            if (!sd_event_run(event.get(), sleepTime.count()))
            {
                break;
            }
        }
    }

  public:
    bool nullResponse = false;
    bool validResponse = false;
    int callbackCount = 0;
    bool response2 = false;

    void pldmResponseCallBack(mctp_eid_t /*eid*/, const pldm_msg* response,
                              size_t respMsgLen)
    {
        if (response == nullptr && respMsgLen == 0)
        {
            nullResponse = true;
        }
        else
        {
            validResponse = true;
        }
        callbackCount++;
    }
};

class ControlledRequest
{
  public:
    ControlledRequest(PldmTransport* /*pldmTransport*/, mctp_eid_t /*eid*/,
                      sdeventplus::Event& /*event*/,
                      pldm::Request&& /*requestMsg*/, uint8_t /*numRetries*/,
                      std::chrono::milliseconds /*responseTimeOut*/,
                      bool /*verbose*/)
    {}

    int start()
    {
        if (startResults.empty())
        {
            return PLDM_SUCCESS;
        }

        auto rc = startResults.front();
        startResults.pop_front();
        return rc;
    }

    void stop()
    {
        stopCount++;
    }

    static void reset()
    {
        startResults.clear();
        stopCount = 0;
    }

    static inline std::deque<int> startResults{};
    static inline int stopCount = 0;
};

TEST_F(HandlerTest, singleRequestResponseScenario)
{
    Handler<NiceMock<MockRequest>> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));
    pldm::Request request{};
    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();
    EXPECT_EQ(instanceId, 0);
    auto rc = reqHandler.registerRequest(
        eid, instanceId, 0, 0, std::move(request),
        [this](mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen) {
            this->pldmResponseCallBack(eid, response, respMsgLen);
        });
    EXPECT_EQ(rc, PLDM_SUCCESS);

    pldm::Response response(sizeof(pldm_msg_hdr) + sizeof(uint8_t));
    auto responsePtr = reinterpret_cast<const pldm_msg*>(response.data());
    reqHandler.handleResponse(eid, instanceId, 0, 0, responsePtr,
                              response.size());

    EXPECT_EQ(validResponse, true);
}

TEST_F(HandlerTest, singleRequestInstanceIdTimerExpired)
{
    Handler<NiceMock<MockRequest>> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));
    pldm::Request request{};
    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();
    EXPECT_EQ(instanceId, 0);
    auto rc = reqHandler.registerRequest(
        eid, instanceId, 0, 0, std::move(request),
        [this](mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen) {
            this->pldmResponseCallBack(eid, response, respMsgLen);
        });
    EXPECT_EQ(rc, PLDM_SUCCESS);

    // Waiting for 500ms so that the instance ID expiry callback is invoked
    waitEventExpiry(milliseconds(500));

    EXPECT_EQ(nullResponse, true);
}

TEST_F(HandlerTest, multipleRequestResponseScenario)
{
    Handler<NiceMock<MockRequest>> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(2), 2,
        milliseconds(100));
    pldm::Request request{};
    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();
    EXPECT_EQ(instanceId, 0);
    auto rc = reqHandler.registerRequest(
        eid, instanceId, 0, 0, std::move(request),
        [this](mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen) {
            this->pldmResponseCallBack(eid, response, respMsgLen);
        });
    EXPECT_EQ(rc, PLDM_SUCCESS);

    pldm::Request requestNxt{};
    auto instanceIdNxtResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdNxtResult);
    auto instanceIdNxt = instanceIdNxtResult.value();
    EXPECT_EQ(instanceIdNxt, 1);
    rc = reqHandler.registerRequest(
        eid, instanceIdNxt, 0, 0, std::move(requestNxt),
        [this](mctp_eid_t eid, const pldm_msg* response, size_t respMsgLen) {
            this->pldmResponseCallBack(eid, response, respMsgLen);
        });
    EXPECT_EQ(rc, PLDM_SUCCESS);

    pldm::Response response(sizeof(pldm_msg_hdr) + sizeof(uint8_t));
    auto responsePtr = reinterpret_cast<const pldm_msg*>(response.data());
    reqHandler.handleResponse(eid, instanceId, 0, 0, responsePtr,
                              response.size());
    EXPECT_EQ(validResponse, true);
    EXPECT_EQ(callbackCount, 1);
    validResponse = false;

    // Waiting for 500ms and handle the response for the first request, to
    // simulate a delayed response for the first request
    waitEventExpiry(milliseconds(500));

    reqHandler.handleResponse(eid, instanceIdNxt, 0, 0, responsePtr,
                              response.size());

    EXPECT_EQ(validResponse, true);
    EXPECT_EQ(callbackCount, 2);
}

TEST_F(HandlerTest, singleRequestResponseScenarioUsingCoroutine)
{
    exec::async_scope scope;
    Handler<NiceMock<MockRequest>> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));

    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();
    EXPECT_EQ(instanceId, 0);

    auto coroFn = [&]() -> exec::task<void> {
        pldm::Request request(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
        const pldm_msg* responseMsg = nullptr;
        size_t responseLen = 0;
        int rc = PLDM_SUCCESS;

        auto requestPtr = std::start_lifetime_as<pldm_msg>(request.data());
        requestPtr->hdr.instance_id = instanceId;

        try
        {
            std::tie(rc, responseMsg, responseLen) =
                co_await reqHandler.sendRecvMsg(eid, std::move(request));
        }
        catch (...)
        {
            std::rethrow_exception(std::current_exception());
        }

        EXPECT_NE(responseLen, 0);

        this->pldmResponseCallBack(eid, responseMsg, responseLen);

        EXPECT_EQ(validResponse, true);
    };
    scope.spawn(coroFn(),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));

    pldm::Response mockResponse(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
    auto mockResponsePtr =
        reinterpret_cast<const pldm_msg*>(mockResponse.data());
    reqHandler.handleResponse(eid, instanceId, 0, 0, mockResponsePtr,
                              mockResponse.size() - sizeof(pldm_msg_hdr));

    stdexec::sync_wait(scope.on_empty());
}

TEST_F(HandlerTest, pendingRequestSendFailureCompletesCoroutine)
{
    ControlledRequest::reset();
    ControlledRequest::startResults = {PLDM_SUCCESS, PLDM_ERROR};

    exec::async_scope scope;
    Handler<ControlledRequest> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));

    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();
    EXPECT_EQ(instanceId, 0);

    auto instanceIdNxtResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdNxtResult);
    auto instanceIdNxt = instanceIdNxtResult.value();
    EXPECT_EQ(instanceIdNxt, 1);

    int rc = PLDM_ERROR;
    int rcNxt = PLDM_SUCCESS;
    size_t responseLen = 0;
    size_t responseLenNxt = 1;
    bool requestDone = false;
    bool requestNxtDone = false;

    auto sendRequest =
        [&](uint8_t requestInstanceId, int& requestRc,
            size_t& requestResponseLen, bool& done) -> exec::task<void> {
        pldm::Request request(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
        auto requestPtr = std::start_lifetime_as<pldm_msg>(request.data());
        requestPtr->hdr.instance_id = requestInstanceId;

        const pldm_msg* responseMsg = nullptr;
        std::tie(requestRc, responseMsg, requestResponseLen) =
            co_await reqHandler.sendRecvMsg(eid, std::move(request));
        done = true;
    };

    scope.spawn(sendRequest(instanceId, rc, responseLen, requestDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));
    scope.spawn(sendRequest(instanceIdNxt, rcNxt, responseLenNxt,
                            requestNxtDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));

    pldm::Response mockResponse(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
    auto mockResponsePtr =
        reinterpret_cast<const pldm_msg*>(mockResponse.data());
    reqHandler.handleResponse(eid, instanceId, 0, 0, mockResponsePtr,
                              mockResponse.size());

    EXPECT_TRUE(requestDone);
    EXPECT_EQ(rc, PLDM_SUCCESS);
    EXPECT_NE(responseLen, 0);
    EXPECT_TRUE(requestNxtDone);
    EXPECT_EQ(rcNxt, PLDM_ERROR_NOT_READY);
    EXPECT_EQ(responseLenNxt, 0);

    stdexec::sync_wait(scope.on_empty());
}

TEST_F(HandlerTest, cancelEndpointRequestsCompletesActiveAndPendingRequests)
{
    ControlledRequest::reset();

    exec::async_scope scope;
    Handler<ControlledRequest> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));

    auto activeInstanceId = instanceIdDb.next(eid);
    auto pendingInstanceId = instanceIdDb.next(eid);
    ASSERT_TRUE(activeInstanceId);
    ASSERT_TRUE(pendingInstanceId);

    int activeRc = PLDM_SUCCESS;
    int pendingRc = PLDM_SUCCESS;
    size_t activeResponseLen = 1;
    size_t pendingResponseLen = 1;
    bool activeDone = false;
    bool pendingDone = false;

    auto sendRequest =
        [&](uint8_t instanceId, int& requestRc, size_t& responseLen,
            bool& done) -> exec::task<void> {
        pldm::Request request(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
        auto requestPtr = std::start_lifetime_as<pldm_msg>(request.data());
        requestPtr->hdr.instance_id = instanceId;

        const pldm_msg* responseMsg = nullptr;
        std::tie(requestRc, responseMsg, responseLen) =
            co_await reqHandler.sendRecvMsg(eid, std::move(request));
        done = true;
    };

    scope.spawn(sendRequest(activeInstanceId.value(), activeRc,
                            activeResponseLen, activeDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));
    scope.spawn(sendRequest(pendingInstanceId.value(), pendingRc,
                            pendingResponseLen, pendingDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));

    EXPECT_FALSE(activeDone);
    EXPECT_FALSE(pendingDone);

    reqHandler.cancelEndpointRequests(eid);

    EXPECT_TRUE(activeDone);
    EXPECT_TRUE(pendingDone);
    EXPECT_EQ(activeRc, PLDM_ERROR_NOT_READY);
    EXPECT_EQ(pendingRc, PLDM_ERROR_NOT_READY);
    EXPECT_EQ(activeResponseLen, 0);
    EXPECT_EQ(pendingResponseLen, 0);
    EXPECT_EQ(ControlledRequest::stopCount, 1);

    stdexec::sync_wait(scope.on_empty());
}

TEST_F(HandlerTest, cancelEndpointRequestsDoesNotAffectOtherEndpoint)
{
    ControlledRequest::reset();

    constexpr mctp_eid_t removedEid = 10;
    constexpr mctp_eid_t otherEid = 11;
    exec::async_scope scope;
    Handler<ControlledRequest> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));

    auto removedActiveInstanceId = instanceIdDb.next(removedEid);
    auto removedPendingInstanceId = instanceIdDb.next(removedEid);
    auto otherInstanceId = instanceIdDb.next(otherEid);
    ASSERT_TRUE(removedActiveInstanceId);
    ASSERT_TRUE(removedPendingInstanceId);
    ASSERT_TRUE(otherInstanceId);

    int removedActiveRc = PLDM_SUCCESS;
    int removedPendingRc = PLDM_SUCCESS;
    int otherRc = PLDM_SUCCESS;
    bool removedActiveDone = false;
    bool removedPendingDone = false;
    bool otherDone = false;

    auto sendRequest = [&](mctp_eid_t requestEid, uint8_t instanceId,
                           int& requestRc, bool& done) -> exec::task<void> {
        pldm::Request request(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
        auto requestPtr = std::start_lifetime_as<pldm_msg>(request.data());
        requestPtr->hdr.instance_id = instanceId;

        const pldm_msg* responseMsg = nullptr;
        size_t responseLen = 1;
        std::tie(requestRc, responseMsg, responseLen) =
            co_await reqHandler.sendRecvMsg(requestEid, std::move(request));
        EXPECT_EQ(responseLen, 0);
        done = true;
    };

    scope.spawn(sendRequest(removedEid, removedActiveInstanceId.value(),
                            removedActiveRc, removedActiveDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));
    scope.spawn(sendRequest(removedEid, removedPendingInstanceId.value(),
                            removedPendingRc, removedPendingDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));
    scope.spawn(sendRequest(otherEid, otherInstanceId.value(), otherRc,
                            otherDone),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));

    reqHandler.cancelEndpointRequests(removedEid);

    EXPECT_TRUE(removedActiveDone);
    EXPECT_TRUE(removedPendingDone);
    EXPECT_EQ(removedActiveRc, PLDM_ERROR_NOT_READY);
    EXPECT_EQ(removedPendingRc, PLDM_ERROR_NOT_READY);
    EXPECT_FALSE(otherDone);
    EXPECT_EQ(ControlledRequest::stopCount, 1);

    reqHandler.cancelEndpointRequests(otherEid);
    EXPECT_TRUE(otherDone);
    EXPECT_EQ(otherRc, PLDM_ERROR_NOT_READY);
    EXPECT_EQ(ControlledRequest::stopCount, 2);

    stdexec::sync_wait(scope.on_empty());
}

TEST_F(HandlerTest, cancellationCallbackCanRegisterNewRequest)
{
    ControlledRequest::reset();
    Handler<ControlledRequest> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));
    auto instanceId = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceId);
    int cancelledCount = 0;
    int newRequestCount = 0;
    ASSERT_EQ(reqHandler.registerRequest(
                  eid, instanceId.value(), 0, 0, {},
                  [&](mctp_eid_t, const pldm_msg*, size_t) {
                      ++cancelledCount;
                      auto newInstanceId = instanceIdDb.next(eid);
                      ASSERT_TRUE(newInstanceId);
                      EXPECT_EQ(reqHandler.registerRequest(
                                    eid, newInstanceId.value(), 0, 0, {},
                                    [&](mctp_eid_t, const pldm_msg*, size_t) {
                                        ++newRequestCount;
                                    }),
                                PLDM_SUCCESS);
                  }),
              PLDM_SUCCESS);

    reqHandler.cancelEndpointRequests(eid);
    EXPECT_EQ(cancelledCount, 1);
    EXPECT_EQ(newRequestCount, 0);
    EXPECT_EQ(ControlledRequest::stopCount, 1);

    reqHandler.cancelEndpointRequests(eid);
    EXPECT_EQ(newRequestCount, 1);
    EXPECT_EQ(ControlledRequest::stopCount, 2);

    reqHandler.cancelEndpointRequests(eid);
    EXPECT_EQ(cancelledCount, 1);
    EXPECT_EQ(newRequestCount, 1);
    EXPECT_EQ(ControlledRequest::stopCount, 2);
}

TEST_F(HandlerTest, singleRequestCancellationScenarioUsingCoroutine)
{
    exec::async_scope scope;
    Handler<NiceMock<MockRequest>> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 2,
        milliseconds(100));
    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();
    EXPECT_EQ(instanceId, 0);

    bool stopped = false;

    auto coroFn = [&]() -> exec::task<void> {
        pldm::Request request(sizeof(pldm_msg_hdr) + sizeof(uint8_t), 0);
        pldm::Response response;

        auto requestPtr = std::start_lifetime_as<pldm_msg>(request.data());
        requestPtr->hdr.instance_id = instanceId;

        co_await reqHandler.sendRecvMsg(eid, std::move(request));

        EXPECT_TRUE(false); // unreachable
    };
    scope.spawn(coroFn() | stdexec::upon_stopped([&] { stopped = true; }),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));

    scope.request_stop();

    EXPECT_TRUE(stopped);

    stdexec::sync_wait(scope.on_empty());
}

TEST_F(HandlerTest, asyncRequestResponseByCoroutine)
{
    struct _
    {
        static exec::task<uint8_t> getTIDTask(Handler<MockRequest>& handler,
                                              mctp_eid_t eid,
                                              uint8_t instanceId, uint8_t& tid)
        {
            pldm::Request request(sizeof(pldm_msg), 0);
            auto requestMsg = std::start_lifetime_as<pldm_msg>(request.data());
            const pldm_msg* responseMsg = nullptr;
            size_t responseLen = 0;

            auto rc = encode_get_tid_req(instanceId, requestMsg);
            EXPECT_EQ(rc, PLDM_SUCCESS);

            std::tie(rc, responseMsg, responseLen) =
                co_await handler.sendRecvMsg(eid, std::move(request));
            EXPECT_NE(responseLen, 0);

            pldm_base_get_tid_resp resp{};
            rc = decode_pldm_base_get_tid_resp(responseMsg, responseLen, &resp);
            EXPECT_EQ(rc, PLDM_SUCCESS);

            tid = resp.tid;
            co_return resp.completion_code;
        }
    };

    exec::async_scope scope;
    Handler<MockRequest> reqHandler(pldmTransport, event, instanceIdDb, false,
                                    seconds(1), 2, milliseconds(100));
    auto instanceIdResult = instanceIdDb.next(eid);
    ASSERT_TRUE(instanceIdResult);
    auto instanceId = instanceIdResult.value();

    uint8_t expectedTid = 1;

    auto coroFn = [&]() -> exec::task<void> {
        uint8_t respTid = 0;

        co_await _::getTIDTask(reqHandler, eid, instanceId, respTid);

        EXPECT_EQ(expectedTid, respTid);
    };
    // Execute a coroutine to send getTID command. The coroutine is suspended
    // until reqHandler.handleResponse() is received.
    scope.spawn(coroFn(),
                exec::default_task_context<void>(stdexec::inline_scheduler{}));

    pldm::Response mockResponse(
        sizeof(pldm_msg_hdr) + PLDM_BASE_GET_TID_RESP_BYTES, 0);
    auto mockResponseMsg =
        std::start_lifetime_as<pldm_msg>(mockResponse.data());

    // Compose response message of getTID command
    pldm_base_get_tid_resp resp{PLDM_SUCCESS, expectedTid};
    size_t payloadLength = PLDM_BASE_GET_TID_RESP_BYTES;
    auto rc = encode_pldm_base_get_tid_resp(instanceId, &resp, mockResponseMsg,
                                            &payloadLength);
    EXPECT_EQ(rc, PLDM_SUCCESS);
    EXPECT_EQ(payloadLength, PLDM_BASE_GET_TID_RESP_BYTES);

    // Send response back to resume getTID coroutine to update respTid by
    // calling  reqHandler.handleResponse() manually
    reqHandler.handleResponse(eid, instanceId, PLDM_BASE, PLDM_GET_TID,
                              mockResponseMsg,
                              mockResponse.size() - sizeof(pldm_msg_hdr));

    stdexec::sync_wait(scope.on_empty());
}

TEST_F(HandlerTest, cancelQueuedRequestPreservesFollowingRequest)
{
    Handler<NiceMock<MockRequest>> reqHandler(
        pldmTransport, event, instanceIdDb, false, seconds(1), 0,
        milliseconds(100));
    auto first = instanceIdDb.next(eid);
    auto cancelled = instanceIdDb.next(eid);
    auto last = instanceIdDb.next(eid);
    ASSERT_TRUE(first);
    ASSERT_TRUE(cancelled);
    ASSERT_TRUE(last);
    int completed = 0;
    auto onResponse = [&](auto, auto, auto) { ++completed; };
    ASSERT_EQ(reqHandler.registerRequest(eid, *first, 0, 0, pldm::Request{},
                                         onResponse),
              PLDM_SUCCESS);
    ASSERT_EQ(
        reqHandler.registerRequest(eid, *cancelled, 0, 0, pldm::Request{},
                                   [](auto, auto, auto) { ADD_FAILURE(); }),
        PLDM_SUCCESS);
    ASSERT_EQ(reqHandler.registerRequest(eid, *last, 0, 0, pldm::Request{},
                                         onResponse),
              PLDM_SUCCESS);

    ASSERT_EQ(reqHandler.unregisterRequest(eid, *cancelled, 0, 0),
              PLDM_SUCCESS);
    pldm::Response response(sizeof(pldm_msg_hdr) + sizeof(uint8_t));
    auto message = reinterpret_cast<const pldm_msg*>(response.data());
    reqHandler.handleResponse(eid, *first, 0, 0, message, 1);
    reqHandler.handleResponse(eid, *cancelled, 0, 0, message, 1);
    reqHandler.handleResponse(eid, *last, 0, 0, message, 1);
    EXPECT_EQ(completed, 2);
}
