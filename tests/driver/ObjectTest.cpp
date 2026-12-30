#include "Fixtures.h"

TEST(Object, BecomesAHandleInAnotherProcess) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_EQ(event.transaction.nr_offsets, 1u);
        EXPECT_EQ(event.transaction.size, sizeof(minib_object_ref));
        minib_object_ref object = objectAt(device, event);
        EXPECT_EQ(object.type, static_cast<__u32>(MINIB_HANDLE));
        EXPECT_NE(object.ref, 0u);
        callAndWait(device, transaction(object, 0));
        reply(device);
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    Event event = expectNext(device, MBR_TRANSACTION);
    expectObject(event.transaction.target, ptr(OBJECT));
    reply(device);
    expectNext(device, MBR_REPLY);
}

TEST(Object, InAReplyBecomesAHandle) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        replyObject(device);
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(event.transaction.target, ptr(OBJECT));
        reply(device);
    });
    Device device;
    minib_object_ref object = lookUp(device);
    EXPECT_EQ(object.type, static_cast<__u32>(MINIB_HANDLE));
    callAndWait(device, transaction(object, 0));
}

TEST(Object, BecomesAPointerAgainInItsOwnProcess) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        Payload payload({ objectAt(device, event) });
        reply(device, carrying({}, 0, payload));
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    Event event = expectNext(device, MBR_REPLY);
    expectObject(objectAt(device, event), ptr(OBJECT));
}

TEST(Object, KeepsItsHandleWhileItIsUsed) {
    Manager service([](Device &device, Channel &) {
        minib_object_ref kept = takeObject(device);
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(objectAt(device, event, 0), kept);
        expectObject(objectAt(device, event, 1), kept);
        reply(device);
    });
    Device device;
    giveObject(device);
    Payload payload({ ptr(OBJECT), ptr(OBJECT) });
    // Already in use, so there is no other MBR_ACQUIRE.
    callAndWait(device, carrying(handle(0), 0, payload));
}

TEST(Object, DifferentObjectsGetDifferentHandles) {
    Manager service([](Device &device, Channel &) {
        minib_object_ref first = takeObject(device);
        minib_object_ref second = takeObject(device);
        EXPECT_NE(first.ref, second.ref);
        // The third is of another process, with the same pointer as the first.
        minib_object_ref third = takeObject(device);
        EXPECT_NE(third.ref, first.ref);
        EXPECT_NE(third.ref, second.ref);
    });
    Peer other([](Device &device, Channel &channel) {
        channel.receive();
        giveObject(device, OBJECT);
    });
    Device device;
    giveObject(device, OBJECT);
    giveObject(device, OBJECT + 8);
    other.send();
}

TEST(Object, HandleCanBePassedOn) {
    Manager service(registry);
    Peer owner([](Device &device, Channel &channel) {
        giveObject(device);
        write(device, MBC_ENTER_LOOPER);
        channel.send();
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(event.transaction.target, ptr(OBJECT));
        EXPECT_EQ(event.transaction.code, 5u);
        reply(device, transaction({}, 6));
    });
    owner.receive();
    Device device;
    Event event = callAndWait(device, transaction(lookUp(device), 5));
    EXPECT_EQ(event.transaction.code, 6u);
}

TEST(Object, HandleZeroStaysHandleZero) {
    Manager service(registry);
    Peer owner([](Device &device, Channel &channel) {
        giveObject(device);
        write(device, MBC_ENTER_LOOPER);
        channel.send();
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(objectAt(device, event), handle(0));
        reply(device);
    });
    owner.receive();
    Device device;
    minib_object_ref object = lookUp(device);
    Payload payload({ handle(0) });
    callAndWait(device, carrying(object, 0, payload));
}

TEST(Object, HandleZeroBecomesThePointerOfTheContextManager) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(objectAt(device, event), ptr(MANAGER));
        reply(device);
    });
    Device device;
    Payload payload({ handle(0) });
    callAndWait(device, carrying(handle(0), 0, payload));
}

TEST(Object, OfTheContextManagerBecomesANormalHandle) {
    Manager service([](Device &device, Channel &) {
        Payload payload({ ptr(MANAGER) });
        expectNext(device, MBR_TRANSACTION);
        reply(device, carrying({}, 0, payload));
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(event.transaction.target, ptr(MANAGER));
        EXPECT_EQ(event.transaction.code, 5u);
        reply(device);
    });
    Device device;
    minib_object_ref object = lookUp(device);
    EXPECT_EQ(object.type, static_cast<__u32>(MINIB_HANDLE));
    EXPECT_NE(object.ref, 0u);
    callAndWait(device, transaction(object, 5));
}

TEST(Object, StaysAPointerInACallToTheOwnProcess) {
    Device device;
    becomeManager(device);
    Payload payload({ ptr(OBJECT), handle(0) });
    write(device,
          Commands().add(MBC_TRANSACTION, carrying(ptr(MANAGER), 0, payload)));
    expectNext(device, MBR_ACQUIRE, OBJECT);
    expectNext(device, MBR_TRANSACTION_COMPLETE);
    Event event = expectNext(device, MBR_TRANSACTION);
    write(device, MBC_ACQUIRE_DONE, ptr(OBJECT));
    expectObject(objectAt(device, event, 0), ptr(OBJECT));
    expectObject(objectAt(device, event, 1), ptr(MANAGER));
    freeBuffer(device, event);
    expectNext(device, MBR_RELEASE, OBJECT);
    reply(device);
    expectNext(device, MBR_REPLY);
}

TEST(Object, TheRestOfThePayloadIsUntouched) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_EQ(event.transaction.size, 51u);
        EXPECT_EQ(event.transaction.nr_offsets, 1u);
        expectObject(objectAt(device, event), ptr(MANAGER));
        auto actual = device.payload(event.transaction);
        auto expected = pattern(51);
        ASSERT_EQ(actual.size(), expected.size());
        for (std::size_t i = 0; i < expected.size(); i++) {
            if (i < 16 || i >= 32) {
                EXPECT_EQ(actual[i], expected[i]) << i;
            }
        }
        reply(device);
    });
    Device device;
    auto data = pattern(51);
    minib_object_ref object = handle(0);
    std::memcpy(&data[16], &object, sizeof(object));
    std::vector<std::uint32_t> offsets = { 16 };
    callAndWait(device, transaction(handle(0), 0, data, offsets));
}
