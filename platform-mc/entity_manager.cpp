#include "entity_manager.hpp"

#include "common/utils.hpp"

#include <libpldm/pdr.h>
#include <libpldm/platform.h>

#include <algorithm>
#include <format>
#include <utility>

namespace pldm
{
namespace platform_mc
{

void EntityManager::addAssociation(EntityAssociation association)
{
    entityAssociations.emplace_back(std::move(association));
}

void EntityManager::addAuxiliaryNames(
    std::shared_ptr<EntityAuxiliaryNames> names)
{
    if (names)
    {
        entityAuxiliaryNamesTbl.emplace_back(std::move(names));
    }
}

const EntityAuxiliaryNames* EntityManager::getTerminusAuxiliaryNames() const
{
    for (const auto& entry : entityAuxiliaryNamesTbl)
    {
        const auto& [key, names] = *entry;
        if (key.containerId == PLDM_PLATFORM_ENTITY_SYSTEM_CONTAINER_ID &&
            !names.empty())
        {
            return entry.get();
        }
    }
    return nullptr;
}

std::optional<EntityKey> EntityManager::findRootContainer() const
{
    auto record = std::ranges::find_if(
        entityAssociations, [](const EntityAssociation& association) {
            return association.associationType ==
                       PLDM_ENTITY_ASSOCIAION_PHYSICAL &&
                   association.containerEntity.containerId ==
                       PLDM_PLATFORM_ENTITY_SYSTEM_CONTAINER_ID;
        });
    if (record != entityAssociations.end())
    {
        return record->containerEntity;
    }

    return std::nullopt;
}

std::optional<std::string_view> EntityManager::findEntityName(
    const EntityKey& key) const
{
    for (const auto& entityAuxiliaryNames : entityAuxiliaryNamesTbl)
    {
        const auto& [entityKey, entityNames] = *entityAuxiliaryNames;
        if (entityKey != key)
        {
            continue;
        }

        for (const auto& [languageTag, name] : entityNames)
        {
            if (languageTag == "en" && !name.empty())
            {
                return name;
            }
        }
    }

    return std::nullopt;
}

std::string EntityManager::getEntityObjectName(
    const EntityKey& key, std::string_view entityTypeName,
    const std::string& terminusName) const
{
    auto name = findEntityName(key);

    if (name)
    {
        // Several name records for the same key still identify one entity.
        const auto duplicate = std::ranges::any_of(
            entityAuxiliaryNamesTbl, [&](const auto& entry) {
                const auto& other = std::get<EntityKey>(*entry);
                return other != key && findEntityName(other) == name;
            });
        if (!duplicate)
        {
            return std::format("{}_{}", terminusName, *name);
        }
    }

    /* The entity instance number is unique within the container of the
     * entity, not within the terminus, so the container ID is part of the
     * name.
     */
    return std::format("Terminus_{}_Container_{}_{}_{}", tid, key.containerId,
                       entityTypeName, key.instanceIdx);
}

void EntityManager::addEntity(const EntityKey& key,
                              const std::string& terminusName)
{
    if (getEntity(key))
    {
        return;
    }

    auto entityTypeName = pldm::dbus_api::getPldmEntityName(key.type);
    if (!entityTypeName)
    {
        lg2::info(
            "Terminus ID {TID}: Skip Entity type {TYPE} instance {INSTANCE} - no Inventory Item interface.",
            "TID", tid, "TYPE", key.type, "INSTANCE", key.instanceIdx);
        return;
    }

    auto name = getEntityObjectName(key, *entityTypeName, terminusName);
    const auto path = inventoryPathBase + name;

    try
    {
        auto typeItemIntf = pldm::dbus_api::createPldmEntityForType(
            utils::DBusHandler::getBus(), path, key.type);
        if (!typeItemIntf)
        {
            lg2::info(
                "Terminus ID {TID}: Skip Entity type {TYPE} instance {INSTANCE} - no Inventory Item interface.",
                "TID", tid, "TYPE", key.type, "INSTANCE", key.instanceIdx);
            return;
        }
        entities.emplace_back(
            std::make_shared<Entity>(key, path, name, std::move(typeItemIntf)));
        lg2::info("Terminus ID {TID}: Created Entity path {PATH}.", "TID", tid,
                  "PATH", path);
    }
    catch (const sdbusplus::exception_t& e)
    {
        lg2::error("Failed to create Entity {PATH} error - {ERROR}", "PATH",
                   path, "ERROR", e);
    }
}

void EntityManager::createEntities(
    const std::optional<EntityKey>& terminusEntityKey,
    const std::string& terminusName, const std::string& inventoryPath)
{
    // Create each object once, even when linked PDRs repeat a child or a
    // nested container appears as both a child and a parent.
    const auto create = [&](const EntityKey& key) {
        if (key != terminusEntityKey)
        {
            addEntity(key, terminusName);
        }
    };
    for (const auto& association : entityAssociations)
    {
        create(association.containerEntity);
        for (const auto& contained : association.containedEntities)
        {
            create(contained);
        }
    }

    // All levels are now available, regardless of PDR order.
    addEntityAssociations(terminusEntityKey, inventoryPath);
}

void EntityManager::addEntityAssociations(
    const std::optional<EntityKey>& terminusEntityKey,
    const std::string& inventoryPath)
{
    for (const auto& association : entityAssociations)
    {
        if (association.associationType != PLDM_ENTITY_ASSOCIAION_PHYSICAL)
        {
            continue;
        }

        std::string containerPath{};
        auto container = getEntity(association.containerEntity);
        if (container)
        {
            containerPath = container->getPath();
        }
        else if (terminusEntityKey &&
                 association.containerEntity == *terminusEntityKey)
        {
            /* The overall terminus entity is exposed by the terminus
             * inventory path.
             */
            containerPath = inventoryPath;
        }

        // An unexposed parent has no association endpoint. Do not
        // substitute the terminus or a more distant ancestor.
        if (containerPath.empty())
        {
            continue;
        }

        for (const auto& contained : association.containedEntities)
        {
            auto entity = getEntity(contained);
            if (!entity)
            {
                continue;
            }

            if (!entity->addContainer(containerPath))
            {
                lg2::error(
                    "Terminus ID {TID}: Entity {PATH} already has a container, skip container {CONTAINER}.",
                    "TID", tid, "PATH", entity->getPath(), "CONTAINER",
                    containerPath);
                continue;
            }

            /* A pair of entity types may publish a further association on
             * top of the containment, which is how the contained entity is
             * reached from its container.
             */
            if (container)
            {
                auto assoc = pldm::dbus_api::findPldmEntityAssociation(
                    contained.type, association.containerEntity.type);
                if (assoc)
                {
                    entity->addAssociation(std::string(assoc->forward),
                                           std::string(assoc->reverse),
                                           container->getPath());
                }
            }
        }
    }
}

std::shared_ptr<Entity> EntityManager::getEntity(const EntityKey& key) const
{
    auto it = std::ranges::find(entities, key, &Entity::getKey);
    return it != entities.end() ? *it : nullptr;
}

} // namespace platform_mc
} // namespace pldm
