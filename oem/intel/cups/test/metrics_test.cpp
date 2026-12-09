#include "oem/intel/cups/cups_aggregator.hpp"
#include "oem/intel/cups/metrics.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <ostream>
#include <string>

#include <gtest/gtest.h>

using namespace pldm::oem_intel;
using pldm::oem_intel::metrics::convertToPercent;
using pldm::oem_intel::metrics::dynamicLoadFactors;

TEST(ConvertToPercent, ShareOfDivider)
{
    EXPECT_DOUBLE_EQ(convertToPercent(25.0, 100.0), 25.0);
    EXPECT_DOUBLE_EQ(convertToPercent(50.0, 200.0), 25.0);
    EXPECT_DOUBLE_EQ(convertToPercent(1.0, 3.0), 100.0 / 3.0);
}

TEST(ConvertToPercent, ZeroValueIsZeroPercent)
{
    EXPECT_DOUBLE_EQ(convertToPercent(0.0, 100.0), 0.0);
}

TEST(ConvertToPercent, ZeroDividerIsGuarded)
{
    EXPECT_DOUBLE_EQ(convertToPercent(10.0, 0.0), 0.0);
}

TEST(DynamicLoadFactors, NulloptUntilEveryDomainHasAnAverage)
{
    std::array<std::optional<double>, domainCount> averages{};
    EXPECT_FALSE(dynamicLoadFactors(averages).has_value());

    averages[0] = 20.0;
    averages[1] = 30.0;
    EXPECT_FALSE(dynamicLoadFactors(averages).has_value());

    averages[2] = 50.0;
    EXPECT_TRUE(dynamicLoadFactors(averages).has_value());
}

TEST(DynamicLoadFactors, AllZeroAveragesAreGuarded)
{
    const std::array<std::optional<double>, domainCount> averages{
        0.0, 0.0, 0.0};
    EXPECT_FALSE(dynamicLoadFactors(averages).has_value());
}

struct DynamicLoadFactorsCase
{
    std::string name;
    std::array<double, domainCount> averages;
    std::array<double, domainCount> expectedFactors;
};

// Print the case by name; otherwise gtest dumps the raw object bytes, which
// include uninitialized std::string storage and trip valgrind.
void PrintTo(const DynamicLoadFactorsCase& testCase, std::ostream* os)
{
    *os << testCase.name;
}

class DynamicLoadFactorsTest :
    public ::testing::TestWithParam<DynamicLoadFactorsCase>
{};

// Each domain's load factor is its share of the summed averages, in percent,
// so the factors are proportional to the averages and sum to 100.
TEST_P(DynamicLoadFactorsTest, WeightsMatchEachDomainsShare)
{
    const auto& param = GetParam();

    std::array<std::optional<double>, domainCount> averages{};
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        averages[domain] = param.averages[domain];
    }

    const auto factors = dynamicLoadFactors(averages);
    ASSERT_TRUE(factors.has_value());

    double sum = 0.0;
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        EXPECT_NEAR((*factors)[domain], param.expectedFactors[domain], 1e-6)
            << "domain " << domain;
        sum += (*factors)[domain];
    }
    EXPECT_NEAR(sum, 100.0, 1e-6);
}

INSTANTIATE_TEST_SUITE_P(
    Cases, DynamicLoadFactorsTest,
    ::testing::Values(
        DynamicLoadFactorsCase{
            "DirectShares", {20.0, 30.0, 50.0}, {20.0, 30.0, 50.0}},
        DynamicLoadFactorsCase{
            "ScaledShares", {40.0, 60.0, 100.0}, {20.0, 30.0, 50.0}},
        DynamicLoadFactorsCase{
            "OneDomainZero", {150.0, 0.0, 50.0}, {75.0, 0.0, 25.0}},
        DynamicLoadFactorsCase{
            "EqualThirds", {1.0, 1.0, 1.0}, {33.333333, 33.333333, 33.333333}},
        DynamicLoadFactorsCase{"FractionalShares",
                               {12.5, 7.25, 80.125},
                               {12.515645, 7.259074, 80.225282}},
        DynamicLoadFactorsCase{"AsymmetricFractional",
                               {45.52279, 85.34560, 7.212121},
                               {32.968295, 61.808578, 5.223127}}),
    [](const testing::TestParamInfo<DynamicLoadFactorsCase>& info) {
        return info.param.name;
    });

TEST(DynamicLoadFactors, FeedCupsIndex)
{
    // Dynamic factors derived from the domain averages weight the instantaneous
    // per-domain percentages into the CUPS Index.
    const std::array<std::optional<double>, domainCount> averages{
        20.0, 30.0, 50.0};
    auto factors = dynamicLoadFactors(averages);
    ASSERT_TRUE(factors.has_value());

    const std::array<std::optional<double>, domainCount> domains{
        40.0, 60.0, 10.0};
    auto index = cupsIndex(domains, *factors);
    ASSERT_TRUE(index.has_value());
    // (20*40 + 30*60 + 50*10) / 100 = 31.0
    EXPECT_DOUBLE_EQ(*index, 31.0);
}
