#include "sensor_monitor.hpp"

#include "metrics.hpp"

#include <phosphor-logging/lg2.hpp>

namespace pldm::oem_intel
{

SensorPairMonitor::SensorPairMonitor(platform_mc::Manager* platformManager)
{
    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        domainSensors[domain] = std::make_unique<CupsMetricSensor>(
            cupsMetrics[domain].sensorName, configuration::chassisPath,
            configuration::averagingPeriod);
    }
    cupsIndexSensor = std::make_unique<CupsMetricSensor>(
        cupsIndexSensorName, configuration::chassisPath,
        configuration::averagingPeriod);

    platformManager->registerSensorUpdateHandler(
        [this](pldm_tid_t tid, const std::string& terminusName,
               uint16_t sensorId, const std::string& sensorName, double value) {
            handleSensorUpdate(tid, terminusName, sensorId, sensorName, value);
        });
}

void SensorPairMonitor::handleSensorUpdate(
    pldm_tid_t /*tid*/, const std::string& terminusName, uint16_t /*sensorId*/,
    const std::string& sensorName, double value)
{
    const std::string_view terminus = terminusName;
    const SensorIdentity sensor{terminus,
                                stripTerminusPrefix(sensorName, terminus)};

    const auto domain = aggregator.record(sensor, value);
    if (!domain)
    {
        return;
    }

    const double percent = *aggregator.domainPercent(*domain);
    domainSensors[*domain]->update(percent);
    domainAverages[*domain] = domainSensors[*domain]->averageValue();
    lg2::debug("OEM-Intel: CUPS {DOMAIN} utilization {PERCENT}%", "DOMAIN",
               cupsMetrics[*domain].domain, "PERCENT", percent);

    const auto loadFactors = metrics::dynamicLoadFactors(domainAverages);
    if (!loadFactors)
    {
        return;
    }

    if (const auto index = aggregator.index(*loadFactors))
    {
        cupsIndexSensor->update(*index);
        lg2::debug("OEM-Intel: CUPS Index {VALUE}", "VALUE", *index);
    }
}

} // namespace pldm::oem_intel
