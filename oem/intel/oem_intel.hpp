#pragma once

#include "cups/sensor_monitor.hpp"
#include "platform-mc/manager.hpp"

#include <memory>

namespace pldm
{
namespace oem_intel
{

class OemINTEL
{
  public:
    OemINTEL() = delete;
    OemINTEL(const OemINTEL&) = delete;
    OemINTEL(OemINTEL&&) = delete;
    OemINTEL& operator=(const OemINTEL&) = delete;
    OemINTEL& operator=(OemINTEL&&) = delete;

    /** Constructs OemINTEL object
     *
     * @param[in] platformManager - MC Platform manager
     */
    explicit OemINTEL(platform_mc::Manager* platformManager)
    {
        sensorPairMonitor =
            std::make_unique<SensorPairMonitor>(platformManager);
    }

  private:
    /** @brief Monitors configured sensor pairs and runs OEM-Intel
     *  operations once both members of a pair have updated readings. */
    std::unique_ptr<SensorPairMonitor> sensorPairMonitor;
};

} // namespace oem_intel
} // namespace pldm
