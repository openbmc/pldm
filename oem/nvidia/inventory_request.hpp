#pragma once

#include "common/types.hpp"

#include <libpldm/base.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace pldm
{
namespace oem_nvidia
{

/** @brief OEM state set of the effecters which make a terminus collect data
 *         and send it as an OEM event
 */
constexpr pdr::StateSetId inventoryRequestStateSet = 0x8002;

/** @brief State which makes the terminus send its inventory event */
constexpr uint8_t inventoryRequestState = 1;

/** @brief Prefix of the auxiliary name of the inventory effecter */
constexpr std::string_view inventoryEffecterPrefix = "InventoryData_";

/** @brief Interval between two inventory requests to one terminus */
constexpr std::chrono::seconds inventoryRequestInterval{60};

/** @brief Whether a composite effecter requests the inventory event
 *
 *  @param[in] names - the auxiliary names of each composite effecter of the
 *                     effecter, in effecter offset order
 *  @param[in] offset - effecter offset of the composite effecter
 *
 *  @return true when an auxiliary name of the composite effecter starts with
 *          inventoryEffecterPrefix
 */
bool isInventoryEffecter(const std::vector<pdr::AuxiliaryNames>& names,
                         uint8_t offset);

/**
 * @class InventoryRequestSchedule
 *
 * @brief Decides when the inventory of each terminus is requested
 */
class InventoryRequestSchedule
{
  public:
    using Clock = std::chrono::steady_clock;

    /** @brief Whether the inventory of a terminus is to be requested now
     *
     *  The first call for a terminus is due. Later calls are due once
     *  inventoryRequestInterval has passed since the last due call.
     *
     *  @param[in] tid - Terminus ID
     *  @param[in] now - the current time
     *
     *  @return true when the request is due, and then now is recorded as the
     *          time of the last request
     */
    bool isDue(pldm_tid_t tid, Clock::time_point now);

  private:
    /** @brief Time of the last request to each terminus */
    std::map<pldm_tid_t, Clock::time_point> lastRequests;
};

} // namespace oem_nvidia
} // namespace pldm
