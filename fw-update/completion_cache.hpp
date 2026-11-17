// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: Copyright OpenBMC Authors
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <libpldm/base.h>
#include <libpldm/firmware_update.h>

namespace pldm::fw_update
{

/** A DeviceUpdater scopes this last-request record to one FD and PLDM type. */
class CompletionCache
{
  public:
    using Clock = std::chrono::steady_clock;
    using Bytes = std::vector<uint8_t>;

    /** ApplyComplete is the largest completion request: three payload bytes. */
    static constexpr size_t maxPayloadBytes = 3;

    /** DSP0240 Table 6 PT3 upper bound for the instance ID expiration
     *  interval. The record expires at this age from the original request and
     *  replaying a cached response does not extend its lifetime. */
    static constexpr auto instanceIdExpirationInterval =
        std::chrono::seconds(6);

    void observe(uint8_t command, uint8_t iid)
    {
        if (entry.command != command || entry.iid != iid)
        {
            entry.valid = false;
        }
    }

    std::optional<Bytes> find(uint8_t command, uint8_t iid,
                              size_t payloadLength, const uint8_t* payload,
                              Clock::time_point now = Clock::now())
    {
        if (!validIdentity(command, iid) || !entry.valid ||
            entry.command != command || entry.iid != iid ||
            !payloadMatches(payloadLength, payload))
        {
            return std::nullopt;
        }
        if (now - entry.received >= instanceIdExpirationInterval)
        {
            entry.valid = false;
            return std::nullopt;
        }
        return Bytes(entry.reply.begin(), entry.reply.end());
    }

    void remember(uint8_t command, uint8_t iid, size_t payloadLength,
                  const uint8_t* payload, const Bytes& reply,
                  Clock::time_point received = Clock::now())
    {
        // Completion responses contain a three-byte header and one CC byte.
        if (!validIdentity(command, iid) ||
            reply.size() != sizeof(pldm_msg_hdr) + sizeof(uint8_t) ||
            reply.back() != PLDM_SUCCESS || payloadLength > maxPayloadBytes)
        {
            return;
        }
        entry.command = command;
        entry.iid = iid;
        entry.payloadLength = payloadLength;
        if (payloadLength != 0)
        {
            std::copy_n(payload, payloadLength, entry.payload.begin());
        }
        entry.reply = {reply[0], reply[1], reply[2], reply[3]};
        entry.received = received;
        entry.valid = true;
    }

  private:
    struct Entry
    {
        bool valid = false;
        uint8_t command = 0;
        uint8_t iid = 0;
        size_t payloadLength = 0;
        std::array<uint8_t, maxPayloadBytes> payload{};
        Clock::time_point received{};
        std::array<uint8_t, 4> reply{};
    } entry;

    bool payloadMatches(size_t payloadLength, const uint8_t* payload) const
    {
        if (payloadLength != entry.payloadLength)
        {
            return false;
        }
        return payloadLength == 0 ||
               std::equal(payload, payload + payloadLength,
                          entry.payload.begin());
    }

    static bool validIdentity(uint8_t command, uint8_t iid)
    {
        return (command == PLDM_TRANSFER_COMPLETE ||
                command == PLDM_VERIFY_COMPLETE ||
                command == PLDM_APPLY_COMPLETE) &&
               iid <= PLDM_INSTANCE_MAX;
    }
};

} // namespace pldm::fw_update
