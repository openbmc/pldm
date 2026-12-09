#pragma once

#include "sensor_types.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>

namespace pldm::oem_intel
{

/** @brief Computes the weighted CUPS Index from the per-domain utilization
 *  percentages. Returns `nullopt` if domain is missing value.
 *
 *  @param[in] domains - per-domain percentages
 *  @param[in] loadFactors - per-domain weights
 */
constexpr std::optional<double> cupsIndex(
    const std::array<std::optional<double>, domainCount>& domains,
    const std::array<double, domainCount>& loadFactors)
{
    double index = 0.0;
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        if (!domains[domain])
        {
            return std::nullopt;
        }
        index += loadFactors[domain] * *domains[domain] / 100.0;
    }
    return index;
}

class CupsAggregator
{
  public:
    /** @brief Records a reading for @p id.
     *
     *  If @p id is a CUPS numerator or denominator sensor, the value is
     *  cached for its terminus. Once that terminus has both members of the
     *  pair, the pair's domain is (re)aggregated across all termini.
     *
     *  @return the domain index whose percentage was (re)computed by this
     * reading, or `nullopt` if @p id is not a CUPS sensor, the
     * pair is not yet complete, or the aggregate is undefined.
     */
    std::optional<std::size_t> record(const SensorIdentity& id, double value);

    /** @brief Current aggregated percentage for @p domain, if available. */
    std::optional<double> domainPercent(std::size_t domain) const
    {
        return domainPercents[domain];
    }

    /** @brief Weighted CUPS Index, if every domain has a value. */
    std::optional<double> index(
        const std::array<double, domainCount>& loadFactors) const
    {
        return cupsIndex(domainPercents, loadFactors);
    }

  private:
    /** @brief Stores last-known reading of each member of a sensor pair.
     * The denominator changes only sporadically while the numerator updates
     * frequently. */
    struct PairState
    {
        std::optional<double> numeratorValue;
        std::optional<double> denominatorValue;
    };

    /** @brief Aggregates the pairs of every terminus in @p domain */
    bool aggregateDomain(std::size_t domain);

    /** Per domain, the pair state of each terminus reporting it */
    std::array<std::map<std::string, PairState>, domainCount> pairStates{};
    std::array<std::optional<double>, domainCount> domainPercents{};
};

} // namespace pldm::oem_intel
