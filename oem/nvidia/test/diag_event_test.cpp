#include "oem/nvidia/diag_event.hpp"

#include <cstdint>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace pldm::oem_nvidia;
using ::testing::ElementsAre;

namespace
{

std::vector<uint8_t> makeEvent(uint8_t formatVersion, uint8_t formatType,
                               uint16_t payloadSize,
                               const std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> event{formatVersion, formatType,
                               static_cast<uint8_t>(payloadSize & 0xff),
                               static_cast<uint8_t>(payloadSize >> 8)};
    event.insert(event.end(), payload.begin(), payload.end());
    return event;
}

} // namespace

TEST(DiagEventData, stripsHeader)
{
    auto event = makeEvent(0x01, 0x00, 3, {0x11, 0x22, 0x33});

    auto payload = decodeDiagEventData(event.data(), event.size());
    ASSERT_TRUE(payload.has_value());
    EXPECT_THAT(*payload, ElementsAre(0x11, 0x22, 0x33));
}

TEST(DiagEventData, payloadSizeIsLittleEndian)
{
    std::vector<uint8_t> data(0x0102, 0xab);
    auto event = makeEvent(0x01, 0x00, 0x0102, data);

    auto payload = decodeDiagEventData(event.data(), event.size());
    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(0x0102, payload->size());
}

TEST(DiagEventData, ignoresBytesAfterPayload)
{
    auto event = makeEvent(0x01, 0x00, 2, {0x11, 0x22, 0x33});

    auto payload = decodeDiagEventData(event.data(), event.size());
    ASSERT_TRUE(payload.has_value());
    EXPECT_THAT(*payload, ElementsAre(0x11, 0x22));
}

TEST(DiagEventData, rejectsShortHeader)
{
    std::vector<uint8_t> event{0x01, 0x00, 0x00};

    EXPECT_FALSE(decodeDiagEventData(event.data(), event.size()));
}

TEST(DiagEventData, rejectsTruncatedPayload)
{
    auto event = makeEvent(0x01, 0x00, 4, {0x11, 0x22, 0x33});

    EXPECT_FALSE(decodeDiagEventData(event.data(), event.size()));
}

TEST(DiagEventData, rejectsUnknownFormatVersion)
{
    auto event = makeEvent(0x02, 0x00, 1, {0x11});

    EXPECT_FALSE(decodeDiagEventData(event.data(), event.size()));
}

TEST(DiagEventData, rejectsReservedFormatType)
{
    auto event = makeEvent(0x01, 0x01, 1, {0x11});

    EXPECT_FALSE(decodeDiagEventData(event.data(), event.size()));
}

TEST(DiagEvents, dropsEventWithoutCollection)
{
    DiagEvents diagEvents;
    auto event = makeEvent(0x01, 0x00, 1, {0x11});

    EXPECT_EQ(PLDM_SUCCESS, diagEvents.handleEvent(1, errorCounterEventClass,
                                                   event.data(), event.size()));
}

TEST(DiagEvents, handsPayloadToCollectionOfTerminus)
{
    DiagEvents diagEvents;
    std::vector<std::pair<uint8_t, std::vector<uint8_t>>> received;
    ASSERT_TRUE(diagEvents.startCollection(
        1, [&received](uint8_t eventClass, std::span<const uint8_t> payload) {
            received.emplace_back(
                eventClass,
                std::vector<uint8_t>(payload.begin(), payload.end()));
        }));

    auto event = makeEvent(0x01, 0x00, 2, {0x11, 0x22});
    EXPECT_EQ(PLDM_SUCCESS, diagEvents.handleEvent(2, errorCounterEventClass,
                                                   event.data(), event.size()));
    EXPECT_TRUE(received.empty());

    EXPECT_EQ(PLDM_SUCCESS, diagEvents.handleEvent(1, pcieTelemetryEventClass,
                                                   event.data(), event.size()));
    ASSERT_EQ(1, received.size());
    EXPECT_EQ(pcieTelemetryEventClass, received[0].first);
    EXPECT_THAT(received[0].second, ElementsAre(0x11, 0x22));
}

TEST(DiagEvents, rejectsInvalidHeaderWithCollection)
{
    DiagEvents diagEvents;
    bool called = false;
    ASSERT_TRUE(diagEvents.startCollection(
        1, [&called](uint8_t, std::span<const uint8_t>) { called = true; }));

    auto event = makeEvent(0x01, 0x00, 4, {0x11});
    EXPECT_EQ(PLDM_ERROR_INVALID_DATA,
              diagEvents.handleEvent(1, errorCounterEventClass, event.data(),
                                     event.size()));
    EXPECT_FALSE(called);
}

TEST(DiagEvents, oneCollectionPerTerminus)
{
    DiagEvents diagEvents;
    auto sink = [](uint8_t, std::span<const uint8_t>) {};

    EXPECT_TRUE(diagEvents.startCollection(1, sink));
    EXPECT_FALSE(diagEvents.startCollection(1, sink));
    EXPECT_TRUE(diagEvents.startCollection(2, sink));
    EXPECT_TRUE(diagEvents.isCollecting(1));

    diagEvents.stopCollection(1);
    EXPECT_FALSE(diagEvents.isCollecting(1));
    EXPECT_TRUE(diagEvents.startCollection(1, sink));
}

TEST(DiagEvents, sinkMayStopCollection)
{
    DiagEvents diagEvents;
    int calls = 0;
    ASSERT_TRUE(diagEvents.startCollection(
        1, [&diagEvents, &calls](uint8_t, std::span<const uint8_t>) {
            calls++;
            diagEvents.stopCollection(1);
        }));

    auto event = makeEvent(0x01, 0x00, 1, {0x11});
    diagEvents.handleEvent(1, errorCounterEventClass, event.data(),
                           event.size());
    diagEvents.handleEvent(1, pcieTelemetryEventClass, event.data(),
                           event.size());

    EXPECT_EQ(1, calls);
    EXPECT_FALSE(diagEvents.isCollecting(1));
}
