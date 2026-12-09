#include "oem/intel/cups/cups_aggregator.hpp"

#include <array>
#include <optional>

#include <gtest/gtest.h>

using namespace pldm::oem_intel;

namespace
{

constexpr std::array<double, domainCount> factors{34.0, 33.0, 33.0};
constexpr std::string_view coreNum = "cups_core_numerator";
constexpr std::string_view coreDen = "cups_core_denominator";
constexpr std::string_view memNum = "cups_memory_numerator";
constexpr std::string_view memDen = "cups_memory_denominator";
constexpr std::string_view iioNum = "cups_iio_numerator";
constexpr std::string_view iioDen = "cups_iio_denominator";
constexpr std::string_view cpu0 = "OOBMSM_1";
constexpr std::string_view cpu1 = "OOBMSM_3";

SensorIdentity id(std::string_view terminus, std::string_view sensor)
{
    return SensorIdentity{terminus, sensor};
}

} // namespace

TEST(CupsAggregator, UnknownSensorIsIgnored)
{
    CupsAggregator agg;
    EXPECT_FALSE(agg.record(id(cpu0, "SomeTemperature"), 42.0).has_value());
    EXPECT_FALSE(agg.record(id(cpu0, "cups_core"), 42.0).has_value());
    for (std::size_t d = 0; d < domainCount; ++d)
    {
        EXPECT_FALSE(agg.domainPercent(d).has_value());
    }
    EXPECT_FALSE(agg.index(factors).has_value());
}

TEST(CupsAggregator, PairIncompleteUntilBothMembersPresent)
{
    CupsAggregator agg;
    // Numerator only
    EXPECT_FALSE(agg.record(id(cpu0, coreNum), 40.0).has_value());
    EXPECT_FALSE(agg.domainPercent(0).has_value());

    // Denominator arrives
    auto domain = agg.record(id(cpu0, coreDen), 400.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_EQ(*domain, 0u);
    ASSERT_TRUE(agg.domainPercent(0).has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 10.0);
}

TEST(CupsAggregator, DenominatorBeforeNumerator)
{
    CupsAggregator agg;
    EXPECT_FALSE(agg.record(id(cpu0, coreDen), 100.0).has_value());
    auto domain = agg.record(id(cpu0, coreNum), 25.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 25.0);
}

TEST(CupsAggregator, AggregatesAcrossCpuNumeratorChange)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 40.0);
    agg.record(id(cpu0, coreDen), 100.0);
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 40.0);

    auto domain = agg.record(id(cpu0, coreNum), 60.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 60.0);
}

TEST(CupsAggregator, AggregatesAcrossCpuDenomoniatorChange)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 40.0);
    agg.record(id(cpu0, coreDen), 100.0);
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 40.0);

    auto domain = agg.record(id(cpu0, coreDen), 200.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 20.0);
}

TEST(CupsAggregator, AggregatesAcrossCpus)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 200.0);
    agg.record(id(cpu0, coreDen), 1000.0);
    agg.record(id(cpu1, coreNum), 600.0);
    auto domain = agg.record(id(cpu1, coreDen), 2000.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 800.0 / 3000.0 * 100.0);
}

TEST(CupsAggregator, CupsIndexNullUntillAllDomainsPresent)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 40.0);
    agg.record(id(cpu0, coreDen), 100.0);
    EXPECT_FALSE(agg.index(factors).has_value());

    agg.record(id(cpu0, memNum), 50.0);
    agg.record(id(cpu0, memDen), 100.0);
    EXPECT_FALSE(agg.index(factors).has_value());

    agg.record(id(cpu0, iioNum), 50.0);
    agg.record(id(cpu0, iioDen), 100.0);
    EXPECT_TRUE(agg.index(factors).has_value());
}

TEST(CupsAggregator, CupsIndexWeightedSum)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 500.0);
    agg.record(id(cpu0, coreDen), 1000.0);
    agg.record(id(cpu0, memNum), 100.0);
    agg.record(id(cpu0, memDen), 1000.0);
    agg.record(id(cpu0, iioNum), 300.0);
    agg.record(id(cpu0, iioDen), 1000.0);

    ASSERT_TRUE(agg.index(factors).has_value());
    // 34*50/100 + 33*10/100 + 33*30/100 = 17 + 3.3 + 9.9 = 30.2
    EXPECT_DOUBLE_EQ(*agg.index(factors), 30.2);
}

TEST(CupsAggregator, ZeroDenominatorIsGuarded)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 5.0);
    EXPECT_FALSE(agg.record(id(cpu0, coreDen), 0.0).has_value());
    EXPECT_FALSE(agg.domainPercent(0).has_value());
}

TEST(CupsAggregator, ZeroNumeratorYieldsZeroPercent)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 0.0);
    auto domain = agg.record(id(cpu0, coreDen), 100.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 0.0);
}

TEST(CupsAggregator, DomainsAreIndependent)
{
    CupsAggregator agg;
    auto d0 = agg.record(id(cpu0, coreNum), 10.0);
    EXPECT_FALSE(d0.has_value());
    agg.record(id(cpu0, coreDen), 100.0);
    // memory numerator should not affect core, and not complete memory
    EXPECT_FALSE(agg.record(id(cpu0, memNum), 20.0).has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 10.0);
    EXPECT_FALSE(agg.domainPercent(1).has_value());
}

TEST(CupsAggregator, AnyTerminusIsAccepted)
{
    CupsAggregator agg;
    EXPECT_FALSE(agg.record(id("ANY_TERMINUS", coreNum), 10.0).has_value());
    auto domain = agg.record(id("ANY_TERMINUS", coreDen), 100.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 10.0);
}

TEST(CupsAggregator, TerminusWithIncompletePairIsSkipped)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 20.0);
    agg.record(id(cpu0, coreDen), 100.0);
    // cpu1 never reports its denominator, so it does not contribute
    EXPECT_FALSE(agg.record(id(cpu1, coreNum), 90.0).has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 20.0);
}

TEST(CupsAggregator, TerminusWithZeroDenominatorIsSkipped)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 20.0);
    agg.record(id(cpu0, coreDen), 100.0);
    agg.record(id(cpu1, coreNum), 50.0);
    auto domain = agg.record(id(cpu1, coreDen), 0.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 20.0);
}

TEST(CupsAggregator, LateTerminusJoinsAggregate)
{
    CupsAggregator agg;
    agg.record(id(cpu0, coreNum), 100.0);
    agg.record(id(cpu0, coreDen), 1000.0);
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 10.0);

    agg.record(id(cpu1, coreNum), 500.0);
    auto domain = agg.record(id(cpu1, coreDen), 1000.0);
    ASSERT_TRUE(domain.has_value());
    EXPECT_DOUBLE_EQ(*agg.domainPercent(0), 30.0);
}

TEST(CupsIndex, NulloptUntilAllDomainsPresent)
{
    std::array<std::optional<double>, domainCount> domains{};
    EXPECT_FALSE(cupsIndex(domains, factors).has_value());
    domains[0] = 45.520;
    domains[1] = 85.340;
    EXPECT_FALSE(cupsIndex(domains, factors).has_value());
    domains[2] = 7.2121;
    ASSERT_TRUE(cupsIndex(domains, factors).has_value());
}

TEST(CupsIndex, WeightedSum)
{
    const std::array<std::optional<double>, domainCount> domains{
        45.52279, 85.34560, 7.212121};

    double expectedResult = 0.0;
    for (std::size_t d = 0; d < domainCount; ++d)
    {
        expectedResult += factors[d] * domains[d].value();
    }
    expectedResult /= 100.0;

    EXPECT_NEAR(cupsIndex(domains, factors).value(), expectedResult, 1e-6);
}
