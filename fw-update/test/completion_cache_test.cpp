// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: Copyright OpenBMC Authors
#include "fw-update/completion_cache.hpp"

#include <chrono>

#include <gtest/gtest.h>

using pldm::fw_update::CompletionCache;
using Clock = CompletionCache::Clock;

TEST(CompletionCacheTest, ReplaysEachCompletionWithoutExtendingExpiry)
{
    for (uint8_t command = PLDM_TRANSFER_COMPLETE;
         command <= PLDM_APPLY_COMPLETE; ++command)
    {
        CompletionCache cache;
        auto now = Clock::now();
        CompletionCache::Bytes reply{3, PLDM_FWUP, command, PLDM_SUCCESS};
        const uint8_t payload = 0;
        cache.remember(command, 3, 1, &payload, reply, now);
        EXPECT_EQ(cache.find(command, 3, 1, &payload, now), reply);
        EXPECT_EQ(
            cache.find(command, 3, 1, &payload, now + std::chrono::seconds(5)),
            reply);
        EXPECT_FALSE(cache.find(command, 3, 1, &payload,
                                now + std::chrono::seconds(6)));
    }
}

TEST(CompletionCacheTest, NewRequestEndsRetryContext)
{
    CompletionCache cache;
    const uint8_t payload = 0;
    cache.remember(PLDM_APPLY_COMPLETE, 3, 1, &payload,
                   {3, PLDM_FWUP, PLDM_APPLY_COMPLETE, PLDM_SUCCESS});
    cache.observe(PLDM_REQUEST_FIRMWARE_DATA, 4);
    EXPECT_FALSE(cache.find(PLDM_APPLY_COMPLETE, 3, 1, &payload));
}

TEST(CompletionCacheTest, DoesNotMatchOtherIdentitiesOrErrors)
{
    CompletionCache cache;
    const uint8_t payload = 0;
    EXPECT_FALSE(cache.find(PLDM_APPLY_COMPLETE, 3, 1, &payload));
    cache.remember(PLDM_APPLY_COMPLETE, 3, 1, &payload,
                   {3, PLDM_FWUP, PLDM_APPLY_COMPLETE,
                    PLDM_ERROR_INVALID_DATA});
    EXPECT_FALSE(cache.find(PLDM_APPLY_COMPLETE, 3, 1, &payload));
    cache.remember(PLDM_APPLY_COMPLETE, 3, 1, &payload,
                   {3, PLDM_FWUP, PLDM_APPLY_COMPLETE, PLDM_SUCCESS});
    EXPECT_FALSE(cache.find(PLDM_VERIFY_COMPLETE, 3, 1, &payload));
    EXPECT_FALSE(cache.find(PLDM_APPLY_COMPLETE, 4, 1, &payload));
}

TEST(CompletionCacheTest, DifferentPayloadOrLengthDoesNotMatch)
{
    CompletionCache cache;
    const uint8_t payload = 0;
    const uint8_t other = 1;
    cache.remember(PLDM_TRANSFER_COMPLETE, 3, 1, &payload,
                   {3, PLDM_FWUP, PLDM_TRANSFER_COMPLETE, PLDM_SUCCESS});
    EXPECT_TRUE(cache.find(PLDM_TRANSFER_COMPLETE, 3, 1, &payload));
    EXPECT_FALSE(cache.find(PLDM_TRANSFER_COMPLETE, 3, 0, nullptr));
    EXPECT_FALSE(cache.find(PLDM_TRANSFER_COMPLETE, 3, 1, &other));
}

TEST(CompletionCacheTest, RejectsInvalidIdentity)
{
    CompletionCache cache;
    const uint8_t payload = 0;
    CompletionCache::Bytes success{3, PLDM_FWUP, PLDM_TRANSFER_COMPLETE,
                                   PLDM_SUCCESS};

    cache.remember(PLDM_REQUEST_FIRMWARE_DATA, 3, 1, &payload, success);
    EXPECT_FALSE(cache.find(PLDM_REQUEST_FIRMWARE_DATA, 3, 1, &payload));

    cache.remember(PLDM_TRANSFER_COMPLETE, PLDM_INSTANCE_MAX + 1, 1, &payload,
                   success);
    EXPECT_FALSE(cache.find(PLDM_TRANSFER_COMPLETE, PLDM_INSTANCE_MAX + 1, 1,
                            &payload));

    cache.remember(PLDM_TRANSFER_COMPLETE, 3, 1, &payload,
                   {3, PLDM_FWUP, PLDM_TRANSFER_COMPLETE});
    EXPECT_FALSE(cache.find(PLDM_TRANSFER_COMPLETE, 3, 1, &payload));
}

TEST(CompletionCacheTest, DeviceSessionsAreIndependent)
{
    CompletionCache first;
    CompletionCache second;
    const uint8_t payload = 0;
    first.remember(PLDM_APPLY_COMPLETE, 3, 1, &payload,
                   {3, PLDM_FWUP, PLDM_APPLY_COMPLETE, PLDM_SUCCESS});
    EXPECT_FALSE(second.find(PLDM_APPLY_COMPLETE, 3, 1, &payload));
    first = CompletionCache{};
    EXPECT_FALSE(first.find(PLDM_APPLY_COMPLETE, 3, 1, &payload));
}

TEST(CompletionCacheTest, StorageIsBoundedAndAllIidsWork)
{
    static_assert(sizeof(CompletionCache) < 128);
    for (uint16_t iid = 0; iid <= PLDM_INSTANCE_MAX; ++iid)
    {
        CompletionCache cache;
        CompletionCache::Bytes reply{static_cast<uint8_t>(iid), PLDM_FWUP,
                                     PLDM_APPLY_COMPLETE, PLDM_SUCCESS};
        const uint8_t payload = 0;
        cache.remember(PLDM_APPLY_COMPLETE, static_cast<uint8_t>(iid), 1,
                       &payload, reply);
        EXPECT_EQ(cache.find(PLDM_APPLY_COMPLETE, static_cast<uint8_t>(iid), 1,
                             &payload),
                  reply);
    }
}
