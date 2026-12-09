#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string_view>

namespace pldm::oem_intel
{

namespace configuration
{

/** @brief Window over which the Average sensors are computed. */
inline constexpr std::chrono::seconds averagingPeriod{3};

/** @brief Inventory path the aggregated utilization sensors associate to
 */
inline constexpr std::string_view chassisPath =
    "/xyz/openbmc_project/inventory/system/board/JC_Baseboard";

} // namespace configuration

/** @brief A CUPS metric */
struct CupsMetric
{
    std::string_view domain;
    std::string_view sensorName;
    std::string_view numerator;
    std::string_view denominator;
};

inline constexpr std::array cupsMetrics{
    CupsMetric{"core", "HostCpuUtilization", "cups_core_numerator",
               "cups_core_denominator"},
    CupsMetric{"memory", "HostMemoryBandwidthUtilization",
               "cups_memory_numerator", "cups_memory_denominator"},
    CupsMetric{"iio", "HostPciBandwidthUtilization", "cups_iio_numerator",
               "cups_iio_denominator"},
};
inline constexpr std::size_t domainCount = cupsMetrics.size();

inline constexpr std::string_view cupsIndexSensorName = "CupsIndex";

/** @brief A sensor identity */
struct SensorIdentity
{
    std::string_view terminusName;
    std::string_view sensorName;

    friend bool operator==(const SensorIdentity&,
                           const SensorIdentity&) = default;
};

/** @brief Member of a CUPS metric's numerator/denominator sensor pair */
enum class PairMember
{
    numerator,
    denominator,
};

/** @brief Position of a sensor within the CUPS metrics */
struct MetricMatch
{
    std::size_t domain; //!< index into `cupsMetrics`
    PairMember member;

    friend bool operator==(const MetricMatch&, const MetricMatch&) = default;
};

/** @brief Finds the CUPS metric a bare sensor name belongs to.
 *
 *  Termini are not listed: a pair is accepted from any terminus reporting
 *  it. Termini whose sensors are unavailable never deliver a reading, so
 *  they do not contribute.
 *
 *  @param[in] sensorName - sensor name without the terminus prefix
 *  @return the metric's domain and pair member, or `nullopt` if
 *          @p sensorName is not a CUPS sensor
 */
constexpr std::optional<MetricMatch> findMetric(std::string_view sensorName)
{
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        if (sensorName == cupsMetrics[domain].numerator)
        {
            return MetricMatch{domain, PairMember::numerator};
        }
        if (sensorName == cupsMetrics[domain].denominator)
        {
            return MetricMatch{domain, PairMember::denominator};
        }
    }
    return std::nullopt;
}

/** @brief Recovers a sensor's bare auxiliary name from the terminus-prefixed
 *  name.
 */
constexpr std::string_view stripTerminusPrefix(std::string_view sensorName,
                                               std::string_view terminus)
{
    if (sensorName.starts_with(terminus) &&
        sensorName.size() > terminus.size() + 1 &&
        sensorName[terminus.size()] == '_')
    {
        sensorName.remove_prefix(terminus.size() + 1);
    }
    return sensorName;
}

} // namespace pldm::oem_intel
