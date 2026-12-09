#include "firmware_inventory_manager.hpp"

#include "common/types.hpp"
#include "common/utils.hpp"

#include <phosphor-logging/lg2.hpp>
#include <xyz/openbmc_project/Inventory/Item/Board/common.hpp>
#include <xyz/openbmc_project/Software/Version/common.hpp>

#include <cctype>

using InventoryItemBoard =
    sdbusplus::common::xyz::openbmc_project::inventory::item::Board;
using SoftwareVersion =
    sdbusplus::common::xyz::openbmc_project::software::Version;

PHOSPHOR_LOG2_USING;

namespace pldm::fw_update
{

namespace
{

constexpr auto mctpUsbDeviceInterface =
    "xyz.openbmc_project.Configuration.MCTPUSBDevice";
constexpr auto inventorySystemPath = "/xyz/openbmc_project/inventory/system";

std::string sanitizeBoardName(std::string name)
{
    for (char& ch : name)
    {
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_')
        {
            ch = '_';
        }
    }
    return name;
}

std::optional<std::filesystem::path> getBoardPathFromMctpUsb(
    const pldm::utils::DBusHandler& handler, const InventoryPath& path)
{
    std::string boardName;
    try
    {
        auto boardVal = handler.getDbusPropertyVariant(path.c_str(), "Board",
                                                       mctpUsbDeviceInterface);
        const auto* board = std::get_if<std::string>(&boardVal);
        if (!board || board->empty())
        {
            return std::nullopt;
        }
        boardName = sanitizeBoardName(*board);
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }

    try
    {
        auto boardPaths = handler.getSubTreePaths(
            inventorySystemPath, 0, {InventoryItemBoard::interface});
        for (const auto& candidate : boardPaths)
        {
            std::filesystem::path candidatePath(candidate);
            if (candidatePath.filename() == boardName)
            {
                return candidatePath;
            }
        }
    }
    catch (const std::exception& e)
    {
        error(
            "Failed to resolve board path for Board '{BOARD}' from '{PATH}': {ERROR}",
            "BOARD", boardName, "PATH", path, "ERROR", e);
    }

    return std::nullopt;
}

} // namespace

void FirmwareInventoryManager::createFirmwareEntry(
    const SoftwareIdentifier& softwareIdentifier,
    const SoftwareName& softwareName, const std::string& activeVersion,
    const base::Descriptors& descriptors, const ComponentInfo& componentInfo,
    std::function<void()> taskCompletionCallback)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    unsigned seed = ts.tv_nsec ^ getpid();
    srandom(seed);

    // Determine the inventory board path for this EID.  If Entity-Manager
    // has provided a mapping, use it; otherwise fall back to a default
    // placeholder path so that a software object can still be created.

    auto& eid = softwareIdentifier.first;
    auto boardPath =
        getInventoryPath(eid)
            .and_then([&](const auto& path) {
                return getBoardPath(*dbusHandler, path);
            })
            .value_or(std::filesystem::path{
                "/xyz/openbmc_project/inventory/system/board/PLDM_Device"});
    const auto boardName = boardPath.filename().string();

    const auto softwarePath = std::format(
        "{}/{}_{}", SoftwareVersion::namespace_path, boardName, softwareName);
    const auto generatedId = std::to_string(utils::generateSwId());

    auto conditions = conditionConfigManager.conditions(softwareName);
    auto conditionArg = generateArg(boardName);

    updateManager.createUpdateManager(
        softwareIdentifier, descriptors, componentInfo, softwarePath,
        generatedId, conditions, conditionArg,
        std::move(taskCompletionCallback));

    softwareMap.insert_or_assign(softwareIdentifier,
                                 std::make_unique<FirmwareInventory>(
                                     softwareIdentifier, softwarePath,
                                     generatedId, activeVersion, boardPath));
}

void FirmwareInventoryManager::deleteFirmwareEntry(const pldm::eid& eid)
{
    std::erase_if(softwareMap,
                  [&](const auto& pair) { return pair.first.first == eid; });
    updateManager.eraseUpdateManagerIf(
        [&](const SoftwareIdentifier& softwareIdentifier) {
            return softwareIdentifier.first == eid;
        });
}

std::optional<std::filesystem::path> getBoardPath(
    const pldm::utils::DBusHandler& handler, const InventoryPath& path)
{
    pldm::utils::GetAncestorsResponse response;

    try
    {
        response =
            handler.getAncestors(path.c_str(), {InventoryItemBoard::interface});
    }
    catch (const sdbusplus::exception_t& e)
    {
        if (auto boardPath = getBoardPathFromMctpUsb(handler, path))
        {
            return boardPath;
        }
        error("Failed to get ancestors for path {PATH}: {ERROR}", "PATH", path,
              "ERROR", e);
        return std::nullopt;
    }

    if (response.empty())
    {
        if (auto boardPath = getBoardPathFromMctpUsb(handler, path))
        {
            return boardPath;
        }
        error(
            "Failed to get unique board path for Inventory path {PATH}, found: {SIZE}",
            "PATH", path, "SIZE", response.size());
        return std::nullopt;
    }

    return std::get<ObjectPath>(response.front());
}

std::optional<InventoryPath> FirmwareInventoryManager::getInventoryPath(
    const pldm::eid& eid) const
{
    for (const auto& [configDbusPath, configMctpInfo] : configurations)
    {
        if (std::get<pldm::eid>(configMctpInfo) == eid)
        {
            return configDbusPath;
        }
    }
    warning("No inventory path found for EID {EID}", "EID", eid);
    return std::nullopt;
}

} // namespace pldm::fw_update
