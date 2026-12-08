// SPDX-License-Identifier: Apache-2.0
#include "../dbus_to_event_handler.hpp"
#include "test/test_instance_id.hpp"

#include <libpldm/platform.h>

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

using namespace pldm::state_sensor;

class DbusToPLDMEventTest : public testing::Test
{
  protected:
    static void sendEventMsg(DbusToPLDMEvent& event, uint8_t eventType,
                             const std::vector<uint8_t>& eventDataVec)
    {
        event.sendEventMsg(eventType, eventDataVec);
    }
};

TEST_F(DbusToPLDMEventTest, exhaustedInstanceIdsDropEventWithoutThrowing)
{
    constexpr uint8_t eid = 9;
    TestInstanceIdDb instanceIdDb{};
    for (uint8_t i = 0; i < pldmMaxInstanceIds; ++i)
    {
        ASSERT_TRUE(instanceIdDb.next(eid).has_value());
    }
    ASSERT_FALSE(instanceIdDb.next(eid).has_value());

    // The match callback must not throw once no instance ID is left. The
    // handler is null so that any attempt to register a request crashes.
    DbusToPLDMEvent event{-1, eid, instanceIdDb, nullptr};
    EXPECT_NO_THROW(sendEventMsg(event, PLDM_SENSOR_EVENT, {0x00}));
}
