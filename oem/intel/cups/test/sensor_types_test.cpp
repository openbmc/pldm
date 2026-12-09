#include "oem/intel/cups/sensor_types.hpp"

#include <chrono>
#include <cstddef>

#include <gtest/gtest.h>

using namespace pldm::oem_intel;

static_assert(domainCount == 3);
static_assert(findMetric("cups_core_numerator") ==
              MetricMatch{0, PairMember::numerator});
static_assert(!findMetric("cups_core").has_value());

TEST(SensorTypes, RedfishSensorNames)
{
    EXPECT_EQ(cupsMetrics[0].sensorName, "HostCpuUtilization");
    EXPECT_EQ(cupsMetrics[1].sensorName, "HostMemoryBandwidthUtilization");
    EXPECT_EQ(cupsMetrics[2].sensorName, "HostPciBandwidthUtilization");
    EXPECT_EQ(cupsIndexSensorName, "CupsIndex");
}

TEST(SensorTypes, FindMetricMatchesEveryPairMember)
{
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        EXPECT_TRUE(findMetric(cupsMetrics[domain].numerator) ==
                    (MetricMatch{domain, PairMember::numerator}));
        EXPECT_TRUE(findMetric(cupsMetrics[domain].denominator) ==
                    (MetricMatch{domain, PairMember::denominator}));
    }
}

TEST(SensorTypes, FindMetricIgnoresOtherSensors)
{
    EXPECT_FALSE(findMetric("SomeTemperature").has_value());
    EXPECT_FALSE(findMetric("cups_core").has_value());
    EXPECT_FALSE(findMetric("OOBMSM_1_cups_core_numerator").has_value());
    EXPECT_FALSE(findMetric("").has_value());
}

TEST(SensorTypes, Configuration)
{
    EXPECT_EQ(configuration::averagingPeriod, std::chrono::seconds{3});
    EXPECT_EQ(configuration::chassisPath,
              "/xyz/openbmc_project/inventory/system/board/JC_Baseboard");
}

TEST(SensorTypes, StripTerminusPrefixRemovesPrefix)
{
    EXPECT_EQ(stripTerminusPrefix("OOBMSM_1_cups_core_numerator", "OOBMSM_1"),
              "cups_core_numerator");
    EXPECT_EQ(stripTerminusPrefix("OOBMSM_7_cups_iio_denominator", "OOBMSM_7"),
              "cups_iio_denominator");
}
