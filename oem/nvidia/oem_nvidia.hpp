#pragma once

#include "libpldmresponder/platform.hpp"
#include "oem/nvidia/inventory_event_handler.hpp"
#include "oem/nvidia/inventory_request.hpp"
#include "oem/nvidia/memory_inventory.hpp"
#include "oem/nvidia/processor_inventory.hpp"
#include "platform-mc/manager.hpp"

#include <libpldm/entity.h>

#include <phosphor-logging/lg2.hpp>

#include <format>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace pldm
{
namespace oem_nvidia
{

static constexpr const uint8_t PLDM_OEM_NVIDIA_LEGACY_CPER_EVENT_CLASS = 0xFA;
static constexpr const uint8_t PLDM_OEM_NVIDIA_INVENTORY_EVENT_CLASS = 0xF3;

/**
 * @class OemNVIDIA
 *
 * @brief class for creating all the OEM NVIDIA handlers
 */
class OemNVIDIA
{
  public:
    OemNVIDIA() = delete;
    OemNVIDIA& operator=(const OemNVIDIA&) = delete;
    OemNVIDIA(OemNVIDIA&&) = delete;
    OemNVIDIA& operator=(OemNVIDIA&&) = delete;

  public:
    /** Constructs OemNVIDIA object
     *
     * @param[in] platformHandler - platformHandler handler
     * @param[in] platformManager - Platform Manager
     */
    explicit OemNVIDIA(responder::platform::Handler* platformHandler,
                       platform_mc::Manager* platformManager) :
        inventoryEventHandler(
            [platformManager](pldm_tid_t tid,
                              const ProcessorInventory& inventory) {
                publishProcessor(platformManager, tid, inventory);
            },
            [this, platformManager](
                pldm_tid_t tid, const std::vector<MemoryInventory>& inventory) {
                publishMemory(platformManager, tid, inventory);
            })
    {
        createOemEventHandler(platformHandler, platformManager);
    }

  private:
    /** @brief Method for creating OEM event handlers
     *
     *  This method registers handlers for backwards compatibility with
     *  event class 0xFA (legacy CPER event class before DSP0248 V1.3.0)
     */
    void createOemEventHandler(responder::platform::Handler* platformHandler,
                               platform_mc::Manager* platformManager)
    {
        /** CPEREvent class (0x07) is only available in DSP0248 V1.3.0.
         *  Before DSP0248 V1.3.0 spec, NVIDIA used OEM event class 0xFA to
         *  report CPER events. For backwards compatibility, handle both
         *  0xFA and standard PLDM_CPER_EVENT (0x07).
         */
        platformHandler->registerEventHandlers(
            PLDM_OEM_NVIDIA_LEGACY_CPER_EVENT_CLASS,
            {[platformManager](const pldm_msg* request, size_t payloadLength,
                               uint8_t formatVersion, uint8_t tid,
                               size_t eventDataOffset) {
                return platformManager->handleCperEvent(
                    request, payloadLength, formatVersion, tid,
                    eventDataOffset);
            }});

        /* Support handling polled events with NVIDIA OEM CPER event class 0xFA
         */
        platformManager->registerPolledEventHandler(
            PLDM_OEM_NVIDIA_LEGACY_CPER_EVENT_CLASS,
            {[platformManager](pldm_tid_t tid, uint16_t eventId,
                               const uint8_t* eventData, size_t eventDataSize) {
                return platformManager->handlePolledCperEvent(
                    tid, eventId, eventData, eventDataSize);
            }});

        platformHandler->registerEventHandlers(
            PLDM_OEM_NVIDIA_INVENTORY_EVENT_CLASS,
            {[this](const pldm_msg* request, const size_t payloadLength,
                    const uint8_t /* formatVersion */, const uint8_t tid,
                    const size_t eventDataOffset) {
                const auto* eventData =
                    reinterpret_cast<const uint8_t*>(request->payload) +
                    eventDataOffset;
                return inventoryEventHandler.handleEvent(
                    tid, eventData, payloadLength - eventDataOffset);
            }});

        platformManager->registerPolledEventHandler(
            PLDM_OEM_NVIDIA_INVENTORY_EVENT_CLASS,
            {[this](const pldm_tid_t tid, const uint16_t /* eventId */,
                    const uint8_t* eventData, const size_t eventDataSize) {
                return inventoryEventHandler.handleEvent(tid, eventData,
                                                         eventDataSize);
            }});

        platformManager->registerOEMPollMethod(
            [this, platformManager](pldm_tid_t tid) {
                return requestInventory(platformManager, tid);
            });
    }

    /** @brief Set the processor fields of an inventory event on the D-Bus
     *         object of the processor of the terminus
     *
     *  The terminus publishes the object for its Processor entity, so the
     *  fields are added to that object and no object is created.
     *
     *  @param[in] platformManager - Platform Manager
     *  @param[in] tid - Terminus ID
     *  @param[in] inventory - the processor fields
     */
    static void publishProcessor(platform_mc::Manager* platformManager,
                                 pldm_tid_t tid,
                                 const ProcessorInventory& inventory)
    {
        auto entities = platformManager->findEntities(tid, PLDM_ENTITY_PROC);
        if (entities.size() != 1)
        {
            lg2::error(
                "Terminus {TID} has {COUNT} processor objects, expected 1, skip its processor inventory",
                "TID", tid, "COUNT", entities.size());
            return;
        }

        auto& entity = *entities.front();
        auto* cpu = entity.getTypeItem<pldm::dbus_api::CpuServer>();
        if (!cpu)
        {
            lg2::error(
                "Processor object {PATH} of terminus {TID} has no Inventory.Item.Cpu interface",
                "PATH", entity.getPath(), "TID", tid);
            return;
        }

        publishProcessorInventory(inventory, *cpu, entity.getDecorators());
    }

    /** @brief Publish the memory devices of an inventory event as D-Bus
     *         objects contained by the processor of the terminus
     *
     *  The terminus has no entity for its memory devices, so one object is
     *  created per device, named after the processor object and the position
     *  of the device in the Memory array. The objects of the previous event
     *  of the terminus are replaced.
     *
     *  @param[in] platformManager - Platform Manager
     *  @param[in] tid - Terminus ID
     *  @param[in] inventory - the memory devices
     */
    void publishMemory(platform_mc::Manager* platformManager, pldm_tid_t tid,
                       const std::vector<MemoryInventory>& inventory)
    {
        memoryObjects.erase(tid);

        auto entities = platformManager->findEntities(tid, PLDM_ENTITY_PROC);
        if (entities.size() != 1)
        {
            lg2::error(
                "Terminus {TID} has {COUNT} processor objects, expected 1, skip its memory inventory",
                "TID", tid, "COUNT", entities.size());
            return;
        }

        const auto& processor = entities.front();
        auto& published = memoryObjects[tid];
        published.processor = processor;

        auto& bus = pldm::utils::DBusHandler::getBus();
        const auto& processorPath = processor->getPath();
        auto processorName =
            processorPath.substr(processorPath.find_last_of('/') + 1);
        for (size_t index = 0; index < inventory.size(); ++index)
        {
            auto name = std::format("{}_Dimm_{}", processorName, index);
            auto path = std::format("{}_Dimm_{}", processorPath, index);
            try
            {
                published.objects.emplace_back(std::make_unique<MemoryObject>(
                    bus, path, name, processorPath, inventory[index]));
            }
            catch (const sdbusplus::exception_t& e)
            {
                lg2::error("Failed to create memory object {PATH}, {ERROR}",
                           "PATH", path, "ERROR", e);
            }
        }
    }

    /** @brief Remove the memory objects whose processor object is gone with
     *         its terminus
     */
    void removeOrphanedMemory()
    {
        std::erase_if(memoryObjects, [](const auto& entry) {
            return entry.second.processor.expired();
        });
    }

    /** @brief Ask a terminus to send its inventory event
     *
     *  Sets the state effecter which the terminus names with
     *  inventoryEffecterPrefix to inventoryRequestState, when the
     *  inventory of the terminus is due according to inventoryRequestSchedule.
     *
     *  @param[in] platformManager - Platform Manager
     *  @param[in] tid - Terminus ID
     *
     *  @return coroutine return_value - PLDM completion code
     */
    exec::task<int> requestInventory(platform_mc::Manager* platformManager,
                                     pldm_tid_t tid)
    {
        removeOrphanedMemory();

        if (!inventoryRequestSchedule.isDue(
                tid, InventoryRequestSchedule::Clock::now()))
        {
            co_return PLDM_SUCCESS;
        }

        for (const auto& stateEffecter :
             platformManager->findStateEffecters(tid, inventoryRequestStateSet))
        {
            auto names = platformManager->getEffecterAuxiliaryNames(
                tid, stateEffecter.effecter->getEffecterId());
            if (!names ||
                !isInventoryEffecter(std::get<2>(*names), stateEffecter.offset))
            {
                continue;
            }

            int rc = co_await platformManager->setStateEffecterState(
                stateEffecter, inventoryRequestState);
            if (rc != PLDM_SUCCESS)
            {
                lg2::error(
                    "Failed to request inventory from terminus {TID}, effecter {EFFECTERID}, response code {RC}",
                    "TID", tid, "EFFECTERID",
                    stateEffecter.effecter->getEffecterId(), "RC", rc);
            }
            co_return rc;
        }

        co_return PLDM_SUCCESS;
    }

    /** @brief Handles inventory events */
    InventoryEventHandler inventoryEventHandler;

    /** @brief Decides when the inventory of each terminus is requested */
    InventoryRequestSchedule inventoryRequestSchedule;

    /** @brief The memory objects of a terminus and the processor which
     *         contains them
     */
    struct PublishedMemory
    {
        std::weak_ptr<platform_mc::Entity> processor;
        std::vector<std::unique_ptr<MemoryObject>> objects;
    };

    /** @brief The memory objects of each terminus */
    std::map<pldm_tid_t, PublishedMemory> memoryObjects;
};

} // namespace oem_nvidia
} // namespace pldm
