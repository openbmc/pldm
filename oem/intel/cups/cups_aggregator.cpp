#include "cups_aggregator.hpp"

namespace pldm::oem_intel
{

std::optional<std::size_t> CupsAggregator::record(const SensorIdentity& id,
                                                  double value)
{
    const auto metric = findMetric(id.sensorName);
    if (!metric)
    {
        return std::nullopt;
    }

    auto& state = pairStates[metric->domain][std::string(id.terminusName)];
    if (metric->member == PairMember::numerator)
    {
        state.numeratorValue = value;
    }
    else
    {
        state.denominatorValue = value;
    }

    if (state.numeratorValue && state.denominatorValue &&
        aggregateDomain(metric->domain))
    {
        return metric->domain;
    }
    return std::nullopt;
}

bool CupsAggregator::aggregateDomain(std::size_t domain)
{
    double sumNumerators = 0.0;
    double sumDenominators = 0.0;
    std::size_t contributing = 0;

    for (const auto& entry : pairStates[domain])
    {
        const auto& state = entry.second;
        // Skip termini with an incomplete pair or a non-positive denominator
        if (!state.numeratorValue || !state.denominatorValue ||
            *state.denominatorValue <= 0.0)
        {
            continue;
        }

        sumNumerators += *state.numeratorValue;
        sumDenominators += *state.denominatorValue;
        ++contributing;
    }

    if (contributing == 0)
    {
        return false;
    }

    domainPercents[domain] = (sumNumerators / sumDenominators) * 100.0;
    return true;
}

} // namespace pldm::oem_intel
