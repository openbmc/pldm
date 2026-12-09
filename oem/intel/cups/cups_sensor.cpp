#include "cups_sensor.hpp"

#include "common/utils.hpp"

#include <phosphor-logging/lg2.hpp>

#include <limits>

namespace pldm::oem_intel
{

UtilizationSensor::UtilizationSensor(std::string_view sensorName,
                                     std::string_view chassisPath) :
    path("/xyz/openbmc_project/sensors/utilization/" + std::string(sensorName))
{
    auto& bus = pldm::utils::DBusHandler::getBus();

    valueIntf = std::make_unique<CupsValueIntf>(bus, path.c_str());
    valueIntf->unit(CupsSensorUnit::Percent);
    valueIntf->minValue(0.0);
    valueIntf->maxValue(100.0);
    valueIntf->value(std::numeric_limits<double>::quiet_NaN());

    // Unavailable until the first value is published
    availabilityIntf =
        std::make_unique<CupsAvailabilityIntf>(bus, path.c_str());
    availabilityIntf->available(false);

    operationalStatusIntf =
        std::make_unique<CupsOperationalStatusIntf>(bus, path.c_str());
    operationalStatusIntf->functional(true);

    associationIntf = std::make_unique<CupsAssociationIntf>(bus, path.c_str());
    associationIntf->associations(
        {{"chassis", "all_sensors", std::string(chassisPath)}});

    lg2::info("OEM-Intel: created CUPS utilization sensor {PATH}", "PATH",
              path);
}

void UtilizationSensor::update(double percent)
{
    valueIntf->value(percent);
    availabilityIntf->available(true);
}

CupsMetricSensor::CupsMetricSensor(std::string_view sensorName,
                                   std::string_view chassisPath,
                                   std::chrono::seconds averagingPeriod) :
    instant(sensorName, chassisPath),
    average("Average" + std::string(sensorName), chassisPath),
    movingAverage(averagingPeriod)
{}

void CupsMetricSensor::update(double percent)
{
    instant.update(percent);
    lastAverage = movingAverage.add(percent);
    average.update(lastAverage);
}

} // namespace pldm::oem_intel
