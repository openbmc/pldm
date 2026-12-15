#include "oem/nvidia/inventory_event_handler.hpp"

#include <libpldm/base.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;

namespace
{

constexpr pldm_tid_t testTid = 1;
constexpr std::string_view document = R"({"Processor":[]})";
constexpr std::string_view processorDocument =
    R"({"Processor":[{"CoreCount":4,"Id":"0x1f"}]})";

constexpr std::string_view memoryDocument =
    R"({"Memory":[{"MemorySizeKB":1024},{"MemoryDataWidth":64}]})";

struct PublishedProcessor
{
    pldm_tid_t tid;
    ProcessorInventory inventory;
};

struct PublishedMemory
{
    pldm_tid_t tid;
    std::vector<MemoryInventory> inventory;
};

InventoryEventHandler makeHandler(std::optional<PublishedProcessor>& published,
                                  std::optional<PublishedMemory>& memory)
{
    return InventoryEventHandler(
        [&published](pldm_tid_t tid, const ProcessorInventory& inventory) {
            published = PublishedProcessor{tid, inventory};
        },
        [&memory](pldm_tid_t tid,
                  const std::vector<MemoryInventory>& inventory) {
            memory = PublishedMemory{tid, inventory};
        });
}

InventoryEventHandler makeHandler(std::optional<PublishedProcessor>& published)
{
    return InventoryEventHandler(
        [&published](pldm_tid_t tid, const ProcessorInventory& inventory) {
            published = PublishedProcessor{tid, inventory};
        },
        [](pldm_tid_t, const std::vector<MemoryInventory>&) {});
}

std::vector<uint8_t> makeEvent(std::string_view payload, uint16_t declaredSize)
{
    std::vector<uint8_t> event{0x01, 0x00,
                               static_cast<uint8_t>(declaredSize & 0xFF),
                               static_cast<uint8_t>(declaredSize >> 8)};
    event.insert(event.end(), payload.begin(), payload.end());
    return event;
}

std::vector<uint8_t> makeEvent(std::string_view payload)
{
    return makeEvent(payload, static_cast<uint16_t>(payload.size()));
}

} // namespace

TEST(ParseInventoryEventPayload, ReturnsDocumentAfterHeader)
{
    auto event = makeEvent(document);

    auto payload = parseInventoryEventPayload(event.data(), event.size());

    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(document, *payload);
}

TEST(ParseInventoryEventPayload, HonoursDeclaredSizeOverTrailingBytes)
{
    auto event = makeEvent(document, 5);

    auto payload = parseInventoryEventPayload(event.data(), event.size());

    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(document.substr(0, 5), *payload);
}

TEST(ParseInventoryEventPayload, TrimsTerminatorCountedInDeclaredSize)
{
    std::string terminated(document);
    terminated.push_back('\0');
    auto event = makeEvent(terminated);

    auto payload = parseInventoryEventPayload(event.data(), event.size());

    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(document, *payload);
}

TEST(ParseInventoryEventPayload, RejectsPayloadOfOnlyTerminators)
{
    auto event = makeEvent(std::string_view("\0\0", 2));

    EXPECT_FALSE(
        parseInventoryEventPayload(event.data(), event.size()).has_value());
}

TEST(ParseInventoryEventPayload, RejectsEventShorterThanHeader)
{
    std::vector<uint8_t> event{0x01, 0x00, 0x04};

    EXPECT_FALSE(
        parseInventoryEventPayload(event.data(), event.size()).has_value());
}

TEST(ParseInventoryEventPayload, RejectsTruncatedPayload)
{
    auto event = makeEvent(document);
    event.resize(event.size() - 1);

    EXPECT_FALSE(
        parseInventoryEventPayload(event.data(), event.size()).has_value());
}

TEST(ParseInventoryEventPayload, RejectsEmptyPayload)
{
    auto event = makeEvent({}, 0);

    EXPECT_FALSE(
        parseInventoryEventPayload(event.data(), event.size()).has_value());
}

TEST(ParseInventoryEventPayload, RejectsNullEventData)
{
    EXPECT_FALSE(parseInventoryEventPayload(nullptr, 16).has_value());
}

TEST(HandleInventoryEvent, RejectsMalformedEvent)
{
    std::optional<PublishedProcessor> published;
    auto handler = makeHandler(published);
    std::vector<uint8_t> event{0x01, 0x00};

    EXPECT_EQ(PLDM_ERROR_INVALID_DATA,
              handler.handleEvent(testTid, event.data(), event.size()));
    EXPECT_FALSE(published.has_value());
}

TEST(HandleInventoryEvent, AcceptsWellFormedEvent)
{
    std::optional<PublishedProcessor> published;
    auto handler = makeHandler(published);
    auto event = makeEvent(document);

    EXPECT_EQ(PLDM_SUCCESS,
              handler.handleEvent(testTid, event.data(), event.size()));
    EXPECT_FALSE(published.has_value());
}

TEST(HandleInventoryEvent, RejectsDocumentWhichIsNotJson)
{
    std::optional<PublishedProcessor> published;
    auto handler = makeHandler(published);
    auto event = makeEvent("{\"Processor\":");

    EXPECT_EQ(PLDM_ERROR_INVALID_DATA,
              handler.handleEvent(testTid, event.data(), event.size()));
    EXPECT_FALSE(published.has_value());
}

TEST(HandleInventoryEvent, PublishesProcessorOfTerminus)
{
    std::optional<PublishedProcessor> published;
    auto handler = makeHandler(published);
    auto event = makeEvent(processorDocument);

    EXPECT_EQ(PLDM_SUCCESS,
              handler.handleEvent(testTid, event.data(), event.size()));
    ASSERT_TRUE(published.has_value());
    EXPECT_EQ(testTid, published->tid);
    EXPECT_EQ(4, published->inventory.coreCount);
    EXPECT_EQ(0x1fU, published->inventory.id);
}

TEST(HandleInventoryEvent, PublishesMemoryOfTerminus)
{
    std::optional<PublishedProcessor> published;
    std::optional<PublishedMemory> memory;
    auto handler = makeHandler(published, memory);
    auto event = makeEvent(memoryDocument);

    EXPECT_EQ(PLDM_SUCCESS,
              handler.handleEvent(testTid, event.data(), event.size()));
    EXPECT_FALSE(published.has_value());
    ASSERT_TRUE(memory.has_value());
    EXPECT_EQ(testTid, memory->tid);
    ASSERT_EQ(2U, memory->inventory.size());
    EXPECT_EQ(1024U, memory->inventory[0].memorySizeInKB);
    EXPECT_EQ(64, memory->inventory[1].memoryDataWidth);
}

TEST(HandleInventoryEvent, PublishesNoMemoryWithoutMemoryArray)
{
    std::optional<PublishedProcessor> published;
    std::optional<PublishedMemory> memory;
    auto handler = makeHandler(published, memory);
    auto event = makeEvent(processorDocument);

    EXPECT_EQ(PLDM_SUCCESS,
              handler.handleEvent(testTid, event.data(), event.size()));
    EXPECT_TRUE(published.has_value());
    EXPECT_FALSE(memory.has_value());
}
