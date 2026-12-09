#pragma once

#include "sensor_types.hpp"

#include <array>
#include <cstddef>
#include <optional>

namespace pldm::oem_intel::metrics
{

constexpr double convertToPercent(double value, double divider)
{
    return divider != 0.0 ? (value / divider) * 100.0 : 0.0;
}

/** @brief Derives the dynamic CUPS Index load factors from the per-domain
 *  average utilizations.
 *
 *  Each domain's weight is its share of the summed per-domain averages,
 *  expressed in percent, so the returned factors sum to 100.
 *
 *  @param[in] averages - per-domain average utilization, indexed like
 *             `cupsMetrics`
 *  @return the per-domain load factors (percent), or `nullopt` until every
 *          domain has an average and they sum to a non-zero value
 */
constexpr std::optional<std::array<double, domainCount>> dynamicLoadFactors(
    const std::array<std::optional<double>, domainCount>& averages)
{
    double divider = 0.0;
    for (const auto& average : averages)
    {
        if (!average)
        {
            return std::nullopt;
        }
        divider += *average;
    }

    if (divider == 0.0)
    {
        return std::nullopt;
    }

    std::array<double, domainCount> factors{};
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        factors[domain] = convertToPercent(*averages[domain], divider);
    }
    return factors;
}

} // namespace pldm::oem_intel::metrics
