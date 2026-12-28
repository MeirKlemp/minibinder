#include "Helpers.h"

#include <cerrno>
#include <unistd.h>

// Shows how the helpers fit together: a context manager and a client.
TEST(DriverSmoke, CallContextManager) {
    Channel ready;
    Process service([&] {
        Device device;
        minib_set_ctx_manager manager = { .object = ptr(0x1000) };
        ASSERT_EQ(device.ioctl(MINIB_SET_CTX_MANAGER, &manager), 0);
        ASSERT_EQ(device.write(Commands().add(MBC_ENTER_LOOPER)).error, 0);

        auto event = device.next();
        ASSERT_TRUE(event);
        ASSERT_EQ(eventName(event->cmd), "MBR_ACQUIRE");
        EXPECT_EQ(event->object.ref, 0x1000u);
        ASSERT_EQ(device.write(Commands().add(MBC_ACQUIRE_DONE, ptr(0x1000))).error,
                  0);
        ready.send();

        event = device.next();
        ASSERT_TRUE(event);
        ASSERT_EQ(eventName(event->cmd), "MBR_TRANSACTION");
        EXPECT_EQ(event->transaction.code, 42u);
        auto data = device.payload(event->transaction);

        minib_free_buffer buffer = { .buffer = event->transaction.buffer };
        ASSERT_EQ(device
                      .write(Commands()
                                 .add(MBC_FREE_BUFFER, buffer)
                                 .add(MBC_REPLY, transaction({}, 0, data)))
                      .error,
                  0);
        event = device.next();
        ASSERT_TRUE(event);
        EXPECT_EQ(eventName(event->cmd), "MBR_TRANSACTION_COMPLETE");
    });
    ready.receive();

    Device device;
    std::vector<std::uint8_t> data = { 1, 2, 3, 4 };
    ASSERT_EQ(device
                  .write(Commands().add(MBC_TRANSACTION,
                                        transaction(handle(0), 42, data)))
                  .error,
              0);
    auto event = device.next();
    ASSERT_TRUE(event);
    EXPECT_EQ(eventName(event->cmd), "MBR_TRANSACTION_COMPLETE");
    event = device.next();
    ASSERT_TRUE(event);
    ASSERT_EQ(eventName(event->cmd), "MBR_REPLY");
    EXPECT_EQ(device.payload(event->transaction), data);
}

TEST(DriverSmoke, BlockedReadTimesOut) {
    Device device;
    EXPECT_EQ(device.read(256, 100).error, ETIMEDOUT);
}
