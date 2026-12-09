#include "oem/intel/cups/moving_average.hpp"

#include <chrono>
#include <deque>
#include <utility>

#include <gtest/gtest.h>

using namespace pldm::oem_intel;
using namespace std::chrono_literals;

using Clock = MovingAverage::Clock;

TEST(MovingAverage, SingleSampleReturnsItself)
{
    MovingAverage avg{10s};
    EXPECT_DOUBLE_EQ(avg.add(42.0, Clock::now()), 42.0);
}

TEST(MovingAverage, MeanOfSamplesWithinWindow)
{
    MovingAverage avg{10s};
    const auto t0 = Clock::now();
    EXPECT_DOUBLE_EQ(avg.add(10.0, t0), 10.0);
    EXPECT_DOUBLE_EQ(avg.add(20.0, t0 + 1s), 15.0);
    EXPECT_DOUBLE_EQ(avg.add(30.0, t0 + 2s), 20.0);
}

TEST(MovingAverage, MeanOfFractionalSamplesWithinWindow)
{
    MovingAverage avg{10s};
    const auto t0 = Clock::now();
    avg.add(8.080, t0);
    avg.add(23.333, t0 + 1s);
    EXPECT_NEAR(avg.add(67.67, t0 + 2s), 33.027667, 1e-6);
}

TEST(MovingAverage, MultipleSamplesEvictedAtOnce)
{
    MovingAverage avg{10s};
    const auto t0 = Clock::now();
    avg.add(10.0, t0);
    avg.add(20.0, t0 + 1s);
    avg.add(30.0, t0 + 2s);
    // Skip multiple samples to evicts all previous at once.
    EXPECT_DOUBLE_EQ(avg.add(100.0, t0 + 15s), 100.0);
}
TEST(MovingAverage, PartialEvictionKeepsSamplesInsideWindow)
{
    MovingAverage avg{10s};
    const auto t0 = Clock::now();
    avg.add(10.0, t0); // evicted at t0+11s
    avg.add(20.0, t0 + 6s);
    EXPECT_DOUBLE_EQ(avg.add(30.0, t0 + 11s), 25.0);
}

TEST(MovingAverage, BoundarySampleAtExactlyWindowEdge)
{
    MovingAverage avg{10s};
    const auto t0 = Clock::now();
    avg.add(10.0, t0);
    EXPECT_DOUBLE_EQ(avg.add(30.0, t0 + 10s), 20.0);
}

TEST(MovingAverage, SlidingWindowSteadyState)
{
    MovingAverage avg{3s};
    const auto t0 = Clock::now();
    EXPECT_DOUBLE_EQ(avg.add(0.0, t0 + 0s), 0.0);
    EXPECT_DOUBLE_EQ(avg.add(1.0, t0 + 1s), 0.5);
    EXPECT_DOUBLE_EQ(avg.add(2.0, t0 + 2s), 1.0);
    // cutoff t0: [0,1,2,3] all kept -> 1.5
    EXPECT_DOUBLE_EQ(avg.add(3.0, t0 + 3s), 1.5);
    // cutoff t0+1s: drop 0 -> [1,2,3,4] -> 2.5
    EXPECT_DOUBLE_EQ(avg.add(4.0, t0 + 4s), 2.5);
    // cutoff t0+2s: drop 1 -> [2,3,4,5] -> 3.5
    EXPECT_DOUBLE_EQ(avg.add(5.0, t0 + 5s), 3.5);
}

TEST(MovingAverage, ConstantInput)
{
    MovingAverage avg{5s};
    const auto t0 = Clock::now();
    for (int i = 0; i < 20; ++i)
    {
        EXPECT_DOUBLE_EQ(avg.add(50.0, t0 + std::chrono::seconds{i}), 50.0);
    }
}

TEST(MovingAverage, CumulativeMean)
{
    MovingAverage avg{100s};
    const auto t0 = Clock::now();
    double sum = 0.0;
    for (int i = 0; i < 100; ++i)
    {
        sum += i;
        const double expected = sum / static_cast<double>(i + 1);
        EXPECT_DOUBLE_EQ(
            avg.add(static_cast<double>(i), t0 + std::chrono::seconds{i}),
            expected);
    }
}
