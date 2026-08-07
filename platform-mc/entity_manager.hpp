#pragma once

#include "entity.hpp"

#include <libpldm/base.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pldm
{
namespace platform_mc
{

inline constexpr auto inventoryPathBase =
    "/xyz/openbmc_project/inventory/system/";

/** @brief One Entity Association PDR (DSP0248 Table 95).
 *
 *  Each key retains its own entity container ID. For logical associations
 *  this can differ from the container ID of the association PDR itself.
 */
struct EntityAssociation
{
    uint8_t associationType;
    EntityKey containerEntity;
    std::vector<EntityKey> containedEntities;
};

/** @brief Own the inventory objects and containment records of one terminus. */
class EntityManager
{
  public:
    explicit EntityManager(pldm_tid_t tid) : tid(tid) {}

    /** @brief Keep all records, including linked PDRs sharing a container ID
     *         (DSP0248 section 11.3).
     */
    void addAssociation(EntityAssociation association);

    /** @brief Collect the names before creating any inventory objects. */
    void addAuxiliaryNames(std::shared_ptr<EntityAuxiliaryNames> names);

    /** @brief Get the auxiliary names of the entity in the system container. */
    const EntityAuxiliaryNames* getTerminusAuxiliaryNames() const;

    /** @brief Find the physical container directly below the system. */
    std::optional<EntityKey> findRootContainer() const;

    /** @brief Create all supported entities and link their physical parents.
     *  The terminus inventory object already represents the terminus entity.
     */
    void createEntities(const std::optional<EntityKey>& terminusEntityKey,
                        const std::string& terminusName,
                        const std::string& inventoryPath);

    /** @brief Return the inventory object for this key or nullptr. */
    std::shared_ptr<Entity> getEntity(const EntityKey& key) const;

  private:
    void addEntity(const EntityKey& key, const std::string& terminusName);
    void addEntityAssociations(
        const std::optional<EntityKey>& terminusEntityKey,
        const std::string& inventoryPath);

    /** @brief Look up the first nonempty English auxiliary name. */
    std::optional<std::string_view> findEntityName(const EntityKey& key) const;

    /** @brief Use a unique auxiliary name or fall back to the entity key. */
    std::string getEntityObjectName(const EntityKey& key,
                                    std::string_view entityTypeName,
                                    const std::string& terminusName) const;

    pldm_tid_t tid;
    std::vector<std::shared_ptr<EntityAuxiliaryNames>> entityAuxiliaryNamesTbl;
    std::vector<EntityAssociation> entityAssociations;
    std::vector<std::shared_ptr<Entity>> entities;
};

} // namespace platform_mc
} // namespace pldm
