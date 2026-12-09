#include "sensor_monitor.hpp"

#include "common/utils.hpp"
#include "metrics.hpp"

#include <phosphor-logging/lg2.hpp>

#include <exception>

namespace pldm::oem_intel
{

namespace
{

constexpr auto inventoryPath = "/xyz/openbmc_project/inventory";

/** @brief Finds the inventory item the CUPS sensors associate to */
std::optional<std::string> findChassisPath()
{
    pldm::utils::GetSubTreeResponse subtree;
    try
    {
        subtree = pldm::utils::DBusHandler().getSubtree(
            inventoryPath, 0, {std::string(configuration::chassisInterface)});
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }

    if (subtree.empty())
    {
        return std::nullopt;
    }
    if (subtree.size() > 1)
    {
        lg2::warning("OEM-Intel: {COUNT} CUPS chassis found, using {PATH}",
                     "COUNT", subtree.size(), "PATH", subtree.front().first);
    }
    return subtree.front().first;
}

} // namespace

SensorPairMonitor::SensorPairMonitor(platform_mc::Manager* platformManager) :
    chassisAddedMatch(pldm::utils::DBusHandler::getBus(),
                      sdbusplus::bus::match::rules::interfacesAddedAtPath(
                          std::string(inventoryPath) + "/"),
                      [this](sdbusplus::message_t& msg) { chassisAdded(msg); })
{
    chassisPath = findChassisPath();
    if (!chassisPath)
    {
        lg2::info("OEM-Intel: waiting for {INTERFACE} for CUPS sensors",
                  "INTERFACE", configuration::chassisInterface);
    }

    platformManager->registerSensorUpdateHandler(
        [this](pldm_tid_t tid, const std::string& terminusName,
               uint16_t sensorId, const std::string& sensorName, double value) {
            handleSensorUpdate(tid, terminusName, sensorId, sensorName, value);
        });
}

void SensorPairMonitor::chassisAdded(sdbusplus::message_t& msg)
{
    if (chassisPath)
    {
        return;
    }

    sdbusplus::object_path path;
    pldm::utils::InterfaceMap interfaces;
    try
    {
        msg.read(path, interfaces);
    }
    catch (const std::exception& e)
    {
        lg2::error("OEM-Intel: failed to read InterfacesAdded, error - {ERROR}",
                   "ERROR", e);
        return;
    }

    if (interfaces.contains(std::string(configuration::chassisInterface)))
    {
        chassisPath = path.str;
        lg2::info("OEM-Intel: CUPS chassis {PATH} added", "PATH", path.str);
    }
}

bool SensorPairMonitor::createSensors()
{
    if (cupsIndexSensor)
    {
        return true;
    }
    if (!chassisPath)
    {
        return false;
    }

    for (std::size_t domain = 0; domain < domainCount; ++domain)
    {
        domainSensors[domain] = std::make_unique<CupsMetricSensor>(
            cupsMetrics[domain].sensorName, *chassisPath,
            configuration::averagingPeriod);
    }
    cupsIndexSensor = std::make_unique<CupsMetricSensor>(
        cupsIndexSensorName, *chassisPath, configuration::averagingPeriod);

    lg2::info("OEM-Intel: CUPS sensors created for chassis {PATH}", "PATH",
              *chassisPath);
    return true;
}

void SensorPairMonitor::handleSensorUpdate(
    pldm_tid_t /*tid*/, const std::string& terminusName, uint16_t /*sensorId*/,
    const std::string& sensorName, double value)
{
    const std::string_view terminus = terminusName;
    const SensorIdentity sensor{terminus,
                                stripTerminusPrefix(sensorName, terminus)};

    const auto domain = aggregator.record(sensor, value);
    if (!domain || !createSensors())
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
