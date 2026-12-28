#include "Fixtures.h"

TEST(FreeBuffer, UnknownBufferIsIgnored) {
    Device device;
    for (std::uint64_t buffer :
         { std::uint64_t{ 0 }, std::uint64_t{ 8 }, std::uint64_t{ MAX_MAP_SIZE },
           ~std::uint64_t{ 0 }, std::uint64_t{ 1 } << 32 })
        freeBuffer(device, buffer);
}

TEST(FreeBuffer, IsIgnoredWithoutAMapping) {
    Device device(0);
    freeBuffer(device, 0);
    freeBuffer(device, 8);
}

TEST(FreeBuffer, MakesRoomForMore) {
    auto data = pattern(3000);
    Manager service(
        [&](Device &device, Channel &) {
            for (int i = 0; i < 50; i++) {
                Event event = expectNext(device, MBR_TRANSACTION);
                EXPECT_EQ(device.payload(event.transaction), data);
                freeBuffer(device, event);
                reply(device, transaction({}, 0, data));
            }
        },
        4096);
    Device device(4096);
    for (int i = 0; i < 50; i++) {
        Event event = callAndWait(device, transaction(handle(0), 0, data));
        EXPECT_EQ(device.payload(event.transaction), data);
        freeBuffer(device, event);
    }
}

// In another order than they were received.
TEST(FreeBuffer, AllTheRoomIsBackAfterEverythingIsFreed) {
    Manager service(
        [](Device &device, Channel &channel) {
            std::vector<Event> events;
            for (int i = 0; i < 4; i++) {
                events.push_back(expectNext(device, MBR_TRANSACTION));
                reply(device);
            }
            for (int i : { 1, 3, 0, 2 })
                freeBuffer(device, events[i]);
            channel.send();
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(device.payload(event.transaction), pattern(4096));
            reply(device);
        },
        4096);
    Device device;
    auto small = pattern(800);
    for (int i = 0; i < 4; i++)
        callAndWait(device, transaction(handle(0), 0, small));
    service.receive();
    auto all = pattern(4096);
    callAndWait(device, transaction(handle(0), 0, all));
}

TEST(FreeBuffer, SecondFreeIsIgnored) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        freeBuffer(device, event);
        freeBuffer(device, event);
        reply(device);
    });
    Device device;
    auto data = pattern(100);
    callAndWait(device, transaction(handle(0), 0, data));
}

TEST(FreeBuffer, PointerInsideAPayloadIsIgnored) {
    Manager service(
        [](Device &device, Channel &) {
            Event event = expectNext(device, MBR_TRANSACTION);
            freeBuffer(device, event.transaction.buffer + 8);
            freeBuffer(device, event.transaction.buffer + 1);
            reply(device);
        },
        4096);
    Device device;
    auto data = pattern(3000);
    callAndWait(device, transaction(handle(0), 0, data));
    // It still takes its room.
    callFails(device, transaction(handle(0), 0, data), MBR_FAILED_REPLY, ENOSPC);
}

TEST(FreeBuffer, BeforeTheReplyIsAllowed) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        freeBuffer(device, event);
        reply(device, transaction({}, 1));
    });
    Device device;
    auto data = pattern(100);
    Event event = callAndWait(device, transaction(handle(0), 0, data));
    EXPECT_EQ(event.transaction.code, 1u);
}

TEST(FreeBuffer, AnotherThreadCanFree) {
    Manager service(
        [](Device &device, Channel &) {
            for (int i = 0; i < 2; i++) {
                Event event = expectNext(device, MBR_TRANSACTION);
                Thread other([&] { freeBuffer(device, event); });
                other.join();
                reply(device);
            }
        },
        4096);
    Device device;
    auto data = pattern(3000);
    callAndWait(device, transaction(handle(0), 0, data));
    callAndWait(device, transaction(handle(0), 0, data));
}

// A payload that wasn't read yet wasn't received, so freeing it is ignored. The
// guess is that it is where the previous one was.
TEST(FreeBuffer, UnreadPayloadIsNotFreed) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        std::uint64_t guess = event.transaction.buffer;
        freeBuffer(device, event);
        reply(device);
        channel.send();
        channel.receive();
        freeBuffer(device, guess);
        event = expectNext(device, MBR_TRANSACTION);
        callAndWait(device, transaction(objectAt(device, event), 0));
        reply(device);
    });
    Device device;
    auto data = pattern(sizeof(minib_object_ref));
    callAndWait(device, transaction(handle(0), 0, data));
    service.receive();
    sendObject(device, MBC_TRANSACTION, handle(0));
    service.send();
    expectNext(device, MBR_TRANSACTION);
    reply(device);
    expectNext(device, MBR_REPLY);
}
