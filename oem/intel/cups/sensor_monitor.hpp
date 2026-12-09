#pragma once

#include "cups_aggregator.hpp"
#include "cups_sensor.hpp"
#include "platform-mc/manager.hpp"
#include "sensor_types.hpp"

#include <libpldm/pldm.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace pldm::oem_intel
{

class SensorPairMonitor
{
  public:
    SensorPairMonitor() = delete;
    SensorPairMonitor(const SensorPairMonitor&) = delete;
    SensorPairMonitor(SensorPairMonitor&&) = delete;
    SensorPairMonitor& operator=(const SensorPairMonitor&) = delete;
    SensorPairMonitor& operator=(SensorPairMonitor&&) = delete;
    ~SensorPairMonitor() = default;

    /** @brief Constructs SensorPairMonitor and registers it with the given
     *  platform-mc Manager to be notified of sensor reading updates.
     *
     *  @param[in] platformManager - MC Platform manager
     */
    explicit SensorPairMonitor(platform_mc::Manager* platformManager);

  private:
    /** @brief Callback invoked by platform-mc for every numeric sensor
     *  reading update.
     *
     *  @param[in] tid - Terminus ID the sensor belongs to
     *  @param[in] terminusName - Terminus name, used together with
     *             `sensorName` to match against configured pairs
     *  @param[in] sensorId - Sensor ID
     *  @param[in] sensorName - Sensor name, used to match against configured
     *             pairs
     *  @param[in] value - Latest sensor reading
     */
    void handleSensorUpdate(pldm_tid_t tid, const std::string& terminusName,
                            uint16_t sensorId, const std::string& sensorName,
                            double value);

    CupsAggregator aggregator;

    /** @brief Latest windowed average cached per domain for dynamic CUPS Index
     * load factors. */
    std::array<std::optional<double>, domainCount> domainAverages{};

    std::array<std::unique_ptr<CupsMetricSensor>, domainCount> domainSensors{};
    std::unique_ptr<CupsMetricSensor> cupsIndexSensor;
};

} // namespace pldm::oem_intel
