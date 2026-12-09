#pragma once

#include "moving_average.hpp"

#include <sdbusplus/server/object.hpp>
#include <xyz/openbmc_project/Association/Definitions/server.hpp>
#include <xyz/openbmc_project/Sensor/Value/server.hpp>
#include <xyz/openbmc_project/State/Decorator/Availability/server.hpp>
#include <xyz/openbmc_project/State/Decorator/OperationalStatus/server.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <string_view>

namespace pldm::oem_intel
{

using CupsValueIntf = sdbusplus::server::object_t<
    sdbusplus::xyz::openbmc_project::Sensor::server::Value>;
using CupsSensorUnit =
    sdbusplus::xyz::openbmc_project::Sensor::server::Value::Unit;
using CupsAvailabilityIntf = sdbusplus::server::object_t<
    sdbusplus::xyz::openbmc_project::State::Decorator::server::Availability>;
using CupsOperationalStatusIntf =
    sdbusplus::server::object_t<sdbusplus::xyz::openbmc_project::State::
                                    Decorator::server::OperationalStatus>;
using CupsAssociationIntf = sdbusplus::server::object_t<
    sdbusplus::xyz::openbmc_project::Association::server::Definitions>;

class UtilizationSensor
{
  public:
    UtilizationSensor() = delete;
    UtilizationSensor(const UtilizationSensor&) = delete;
    UtilizationSensor(UtilizationSensor&&) = delete;
    UtilizationSensor& operator=(const UtilizationSensor&) = delete;
    UtilizationSensor& operator=(UtilizationSensor&&) = delete;
    ~UtilizationSensor() = default;

    /** @brief Creates the D-Bus object for the given sensor.
     *  @param[in] sensorName - sensor name, e.g. "HostCpuUtilization"
     *  @param[in] chassisPath - inventory path to associate the sensor with so
     *             bmcweb exposes it under a Redfish Chassis
     */
    UtilizationSensor(std::string_view sensorName,
                      std::string_view chassisPath);

    /** @brief Publishes the latest utilization and marks the sensor
     *  available.
     *  @param[in] percent - utilization in the range [0, 100]
     */
    void update(double percent);

  private:
    std::string path;
    std::unique_ptr<CupsValueIntf> valueIntf;
    std::unique_ptr<CupsAvailabilityIntf> availabilityIntf;
    std::unique_ptr<CupsOperationalStatusIntf> operationalStatusIntf;
    std::unique_ptr<CupsAssociationIntf> associationIntf;
};

class CupsMetricSensor
{
  public:
    CupsMetricSensor() = delete;
    CupsMetricSensor(const CupsMetricSensor&) = delete;
    CupsMetricSensor(CupsMetricSensor&&) = delete;
    CupsMetricSensor& operator=(const CupsMetricSensor&) = delete;
    CupsMetricSensor& operator=(CupsMetricSensor&&) = delete;
    ~CupsMetricSensor() = default;

    /** @brief Creates the instantaneous and average sensors for a metric.
     *  @param[in] sensorName - base name, e.g. "HostCpuUtilization"
     *  @param[in] chassisPath - inventory path for the Redfish association
     *  @param[in] averagingPeriod - window for the average sensor
     */
    CupsMetricSensor(std::string_view sensorName, std::string_view chassisPath,
                     std::chrono::seconds averagingPeriod);

    /** @brief Publishes @p percent to both sensors. */
    void update(double percent);

    /** @brief The most recently published windowed average. */
    double averageValue() const
    {
        return lastAverage;
    }

  private:
    /** Instantaneous (`<sensorName>`) */
    UtilizationSensor instant;
    /** Time-windowed average (`Average<sensorName>`) */
    UtilizationSensor average;
    MovingAverage movingAverage;
    double lastAverage = 0.0;
};

} // namespace pldm::oem_intel
