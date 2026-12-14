#include "inventory_request.hpp"

#include <algorithm>

namespace pldm
{
namespace oem_nvidia
{

bool isInventoryEffecter(const std::vector<pdr::AuxiliaryNames>& names,
                         uint8_t offset)
{
    if (offset >= names.size())
    {
        return false;
    }

    return std::ranges::any_of(names[offset], [](const auto& name) {
        return name.second.starts_with(inventoryEffecterPrefix);
    });
}

bool InventoryRequestSchedule::isDue(pldm_tid_t tid, Clock::time_point now)
{
    auto it = lastRequests.find(tid);
    if (it != lastRequests.end() && now - it->second < inventoryRequestInterval)
    {
        return false;
    }

    lastRequests.insert_or_assign(tid, now);
    return true;
}

} // namespace oem_nvidia
} // namespace pldm
