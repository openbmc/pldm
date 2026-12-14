#include "oem/nvidia/inventory_request.hpp"

#include <chrono>
#include <vector>

#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;
using pldm::pdr::AuxiliaryNames;

namespace
{

using Clock = InventoryRequestSchedule::Clock;

const std::vector<AuxiliaryNames> effecterNames{
    {{"en", "EFFECTER1"}},
    {{"en", "EFFECTER2"}, {"fr", "InventoryData_1"}},
};

} // namespace

TEST(IsInventoryEffecter, MatchesAnyNameOfTheOffset)
{
    EXPECT_TRUE(isInventoryEffecter(effecterNames, 1));
}

TEST(IsInventoryEffecter, IgnoresNamesOfOtherOffsets)
{
    EXPECT_FALSE(isInventoryEffecter(effecterNames, 0));
}

TEST(IsInventoryEffecter, RejectsOffsetWithoutNames)
{
    EXPECT_FALSE(isInventoryEffecter(effecterNames, 2));
    EXPECT_FALSE(isInventoryEffecter({}, 0));
}

TEST(IsInventoryEffecter, RequiresPrefixAtStartOfName)
{
    const std::vector<AuxiliaryNames> names{
        {{"en", "OldInventoryData_0"}},
    };
    EXPECT_FALSE(isInventoryEffecter(names, 0));
}

TEST(InventoryRequestSchedule, FirstRequestIsDue)
{
    InventoryRequestSchedule schedule;
    EXPECT_TRUE(schedule.isDue(1, Clock::time_point{}));
}

TEST(InventoryRequestSchedule, NextRequestWaitsForInterval)
{
    InventoryRequestSchedule schedule;
    const Clock::time_point start{std::chrono::hours(1)};

    ASSERT_TRUE(schedule.isDue(1, start));
    EXPECT_FALSE(schedule.isDue(1, start + inventoryRequestInterval -
                                       std::chrono::seconds(1)));
    EXPECT_TRUE(schedule.isDue(1, start + inventoryRequestInterval));
}

TEST(InventoryRequestSchedule, IntervalRestartsFromLastDueRequest)
{
    InventoryRequestSchedule schedule;
    const Clock::time_point start{std::chrono::hours(1)};
    const auto second = start + inventoryRequestInterval;

    ASSERT_TRUE(schedule.isDue(1, start));
    ASSERT_TRUE(schedule.isDue(1, second));
    EXPECT_FALSE(schedule.isDue(1, second + inventoryRequestInterval -
                                       std::chrono::seconds(1)));
}

TEST(InventoryRequestSchedule, TerminiAreScheduledSeparately)
{
    InventoryRequestSchedule schedule;
    const Clock::time_point start{std::chrono::hours(1)};

    ASSERT_TRUE(schedule.isDue(1, start));
    EXPECT_TRUE(schedule.isDue(2, start + std::chrono::seconds(1)));
    EXPECT_FALSE(schedule.isDue(1, start + std::chrono::seconds(1)));
}
