#pragma once

#include "platform-mc/terminus_manager.hpp"

#include <functional>
#include <queue>
#include <utility>

#include <gmock/gmock.h>

namespace pldm
{
namespace platform_mc
{

class MockTerminusManager : public TerminusManager
{
  public:
    MockTerminusManager(sdeventplus::Event& event, RequesterHandler& handler,
                        pldm::InstanceIdDb& instanceIdDb,
                        TerminiMapper& termini, Manager* manager) :
        TerminusManager(event, handler, instanceIdDb, termini, manager,
                        pldm::BmcMctpEid)
    {}

    exec::task<int> sendRecvPldmMsgOverMctp(
        mctp_eid_t /*eid*/, Request& /*request*/, const pldm_msg** responseMsg,
        size_t* responseLen) override
    {
        if (responseMsgs.empty() || responseMsg == nullptr ||
            responseLen == nullptr)
        {
            co_return PLDM_ERROR;
        }

        *responseMsg = responseMsgs.front();
        *responseLen = responseLens.front() - sizeof(pldm_msg_hdr);

        responseMsgs.pop();
        responseLens.pop();

        responseCount++;
        if (responseHook && responseCount == responseHookAt)
        {
            auto hook = std::exchange(responseHook, {});
            hook();
        }
        co_return PLDM_SUCCESS;
    }

    void setResponseHookAfter(size_t responseOffset, std::function<void()> hook)
    {
        responseHookAt = responseCount + responseOffset;
        responseHook = std::move(hook);
    }

    size_t getQueuedResponseCount() const
    {
        return responseMsgs.size();
    }

    const std::vector<MctpInfos>& getCancelledMctpInfos() const
    {
        return cancelledMctpInfos;
    }

    int enqueueResponse(pldm_msg* responseMsg, size_t responseLen)
    {
        if (responseMsg == nullptr)
        {
            return PLDM_ERROR_INVALID_DATA;
        }

        if (responseLen <= sizeof(pldm_msg_hdr))
        {
            return PLDM_ERROR_INVALID_LENGTH;
        }

        responseMsgs.push(responseMsg);
        responseLens.push(responseLen);
        return PLDM_SUCCESS;
    }

    int clearQueuedResponses()
    {
        while (!responseMsgs.empty())
        {
            responseMsgs.pop();
            responseLens.pop();
        }
        return PLDM_SUCCESS;
    }

  protected:
    void cancelMctpEndpointRequests(const MctpInfos& mctpInfos) override
    {
        cancelledMctpInfos.emplace_back(mctpInfos);
        TerminusManager::cancelMctpEndpointRequests(mctpInfos);
    }

  private:
    std::vector<MctpInfos> cancelledMctpInfos;

  public:
    std::queue<pldm_msg*> responseMsgs;
    std::queue<size_t> responseLens;
    size_t responseCount = 0;
    size_t responseHookAt = 0;
    std::function<void()> responseHook;
};

} // namespace platform_mc
} // namespace pldm
