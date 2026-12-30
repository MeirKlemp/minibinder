#include "Fixtures.h"

namespace {

// A context manager that keeps the payload of the first transaction until send().
void freeLater(Device &device, Channel &channel) {
    Event event = expectNext(device, MBR_TRANSACTION);
    reply(device);
    channel.receive();
    freeBuffer(device, event);
}

// Gives OBJECT to the client, and then handles its calls until it is released.
void ownerUntilRelease(Device &device, Channel &channel) {
    expectNext(device, MBR_TRANSACTION);
    replyObject(device);
    for (;;) {
        auto event = device.next();
        ASSERT_TRUE(event) << "expected calls and an MBR_RELEASE";
        if (event->cmd == MBR_RELEASE) {
            expectObject(event->object, ptr(OBJECT));
            break;
        }
        ASSERT_EQ(eventName(event->cmd), "MBR_TRANSACTION");
        expectObject(event->transaction.target, ptr(OBJECT));
        reply(device);
    }
    channel.send();
}

} // namespace

TEST(Refcount, SenderReadsTheAcquireAndNotALooper) {
    Manager service(freeLater);
    Device device;
    Signal ready;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        ready.send();
        expectNothing(device);
    });
    ready.wait();
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    looper.join();
    service.send();
}

TEST(Refcount, LooperReadsTheRelease) {
    Manager service(freeLater);
    Device device;
    Signal ready;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        ready.send();
        expectNext(device, MBR_RELEASE, OBJECT);
    });
    ready.wait();
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    service.send();
    looper.join();
    expectNothing(device);
}

TEST(Refcount, UnfreedPayloadKeepsTheObject) {
    Manager service(freeLater);
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    write(device, MBC_ENTER_LOOPER);
    expectNothing(device);
    service.send();
    expectNext(device, MBR_RELEASE, OBJECT);
    expectNothing(device);
}

TEST(Refcount, EveryPayloadKeepsTheObject) {
    Manager service([](Device &device, Channel &channel) {
        Event first = expectNext(device, MBR_TRANSACTION);
        reply(device);
        Event second = expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.receive();
        freeBuffer(device, first);
        channel.send();
        channel.receive();
        freeBuffer(device, second);
    });
    Device device;
    giveObject(device);
    Payload payload({ ptr(OBJECT), ptr(OBJECT) });
    callAndWait(device, carrying(handle(0), 0, payload));
    write(device, MBC_ENTER_LOOPER);
    service.send();
    service.receive();
    expectNothing(device);
    service.send();
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(Refcount, EveryProcessKeepsTheObject) {
    auto client = [](Device &device, Channel &channel) {
        channel.receive();
        Event event = callAndWait(device, transaction(handle(0), 0));
        channel.send();
        channel.receive();
        freeBuffer(device, event);
        channel.send();
    };
    Peer first(client);
    Peer second(client);
    Device device;
    becomeManager(device);
    first.send();
    expectNext(device, MBR_TRANSACTION);
    replyObject(device);
    first.receive();
    second.send();
    expectNext(device, MBR_TRANSACTION);
    Payload payload({ ptr(OBJECT) });
    reply(device, carrying({}, 0, payload));
    second.receive();
    first.send();
    first.receive();
    expectNothing(device);
    second.send();
    second.receive();
    expectNext(device, MBR_RELEASE, OBJECT);
    expectNothing(device);
}

TEST(Refcount, ReleaseWaitsForAcquireDone) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.receive();
        freeBuffer(device, event);
        channel.send();
    });
    Device device;
    Payload payload({ ptr(OBJECT) });
    write(device, Commands().add(MBC_TRANSACTION, carrying(handle(0), 0, payload)));
    expectNext(device, MBR_ACQUIRE, OBJECT);
    expectNext(device, MBR_TRANSACTION_COMPLETE);
    expectNext(device, MBR_REPLY);
    write(device, MBC_ENTER_LOOPER);
    service.send();
    service.receive();
    expectNothing(device);
    write(device, MBC_ACQUIRE_DONE, ptr(OBJECT));
    expectNext(device, MBR_RELEASE, OBJECT);
}

// The thread that writes the MBC_ACQUIRE_DONE isn't a looper.
TEST(Refcount, LooperReadsTheReleaseThatWaitedForAcquireDone) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.receive();
        freeBuffer(device, event);
        channel.send();
    });
    Device device;
    std::atomic<pid_t> tid = 0;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        tid = gettid();
        expectNext(device, MBR_RELEASE, OBJECT);
    });
    Payload payload({ ptr(OBJECT) });
    write(device, Commands().add(MBC_TRANSACTION, carrying(handle(0), 0, payload)));
    expectNext(device, MBR_ACQUIRE, OBJECT);
    expectNext(device, MBR_TRANSACTION_COMPLETE);
    expectNext(device, MBR_REPLY);
    service.send();
    service.receive();
    waitUntilAsleep(tid);
    write(device, MBC_ACQUIRE_DONE, ptr(OBJECT));
    looper.join();
}

TEST(Refcount, ObjectCanBeSentAgainAfterItsRelease) {
    Manager service([](Device &device, Channel &channel) {
        for (int i = 0; i < 2; i++) {
            Event event = expectNext(device, MBR_TRANSACTION);
            reply(device);
            channel.receive();
            freeBuffer(device, event);
        }
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    write(device, MBC_ENTER_LOOPER);
    service.send();
    expectNext(device, MBR_RELEASE, OBJECT);

    // The same as the first time.
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    service.send();
    expectNext(device, MBR_RELEASE, OBJECT);
}

// Nobody uses the object by the time that its MBR_ACQUIRE would be read.
TEST(Refcount, ShortUseIsNotRead) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        freeBuffer(device, event);
        reply(device);
        channel.send();
    });
    Device device;
    write(device, MBC_ENTER_LOOPER);
    Payload payload({ ptr(OBJECT) });
    write(device, Commands().add(MBC_TRANSACTION, carrying(handle(0), 0, payload)));
    service.receive();
    expectNext(device, MBR_TRANSACTION_COMPLETE);
    expectNext(device, MBR_REPLY);
    expectNothing(device);
}

TEST(Refcount, ObjectOfAFailedTransactionIsNotRead) {
    Manager service([](Device &, Channel &) {});
    Device device;
    write(device, MBC_ENTER_LOOPER);
    Payload payload({ ptr(OBJECT), handle(1234) });
    callFails(device, carrying(handle(0), 0, payload), MBR_FAILED_REPLY, EINVAL);
    expectNothing(device);
}

TEST(Refcount, AcquireKeepsTheHandleAfterThePayload) {
    Manager service(ownerUntilRelease);
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    minib_object_ref object = objectAt(device, event);
    write(device, MBC_ACQUIRE, object);
    freeBuffer(device, event);
    callAndWait(device, transaction(object, 0));
    write(device, MBC_RELEASE, object);
    service.receive();
}

TEST(Refcount, EveryAcquireNeedsARelease) {
    Manager service(ownerUntilRelease);
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    minib_object_ref object = objectAt(device, event);
    write(device, Commands().add(MBC_ACQUIRE, object).add(MBC_ACQUIRE, object));
    freeBuffer(device, event);
    write(device, MBC_RELEASE, object);
    callAndWait(device, transaction(object, 0));
    write(device, MBC_RELEASE, object);
    service.receive();
}

TEST(Refcount, HandleWithoutReferencesIsGone) {
    Manager service(ownerUntilRelease);
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    minib_object_ref object = objectAt(device, event);
    freeBuffer(device, event);
    service.receive();
    callFails(device, transaction(object, 0), MBR_FAILED_REPLY, EINVAL);
    Payload payload({ object });
    callFails(device, carrying(handle(0), 0, payload), MBR_FAILED_REPLY, EINVAL);
    // Acquiring it doesn't bring it back.
    write(device, MBC_ACQUIRE, object);
    callFails(device, transaction(object, 0), MBR_FAILED_REPLY, EINVAL);
}

TEST(Refcount, ExcessReleaseDoesNotDropThePayloadsReference) {
    Manager service(ownerUntilRelease);
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    minib_object_ref object = objectAt(device, event);
    write(device, MBC_RELEASE, object);
    write(device, MBC_ACQUIRE, object);
    write(device, MBC_RELEASE, object);
    write(device, MBC_RELEASE, object);
    callAndWait(device, transaction(object, 0));
    freeBuffer(device, event);
    service.receive();
}

TEST(Refcount, UnknownObjectsAreIgnored) {
    Device device(0);
    for (std::uint32_t cmd : { MBC_ACQUIRE, MBC_RELEASE }) {
        write(device, cmd, handle(1234));
        write(device, cmd, handle(~0ull));
        write(device, cmd, ptr(OBJECT));
        write(device, cmd, ptr(0));
    }
    expectNothing(device);
}

TEST(Refcount, UnknownTypeFailsWithEINVAL) {
    Device device(0);
    minib_object_ref object = { .ref = 0, .type = 2, .__pad = 0 };
    for (std::uint32_t cmd : { MBC_ACQUIRE, MBC_RELEASE }) {
        IoResult result =
            device.write(Commands().add(MBC_EXIT_LOOPER).add(cmd, object));
        EXPECT_EQ(result.error, EINVAL);
        EXPECT_EQ(result.writeConsumed, sizeof(std::uint32_t));
    }
}

TEST(Refcount, HandleZeroIsNotCounted) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        reply(device);
        expectNothing(device);
    });
    Device device;
    for (int i = 0; i < 3; i++)
        write(device, MBC_RELEASE, handle(0));
    write(device, MBC_ACQUIRE, handle(0));
    write(device, MBC_RELEASE, handle(0));
    callAndWait(device, transaction(handle(0), 0));
}

TEST(Refcount, HandleZeroWithoutAContextManagerDoesNothing) {
    Device device(0);
    write(device, MBC_ACQUIRE, handle(0));
    write(device, MBC_RELEASE, handle(0));
    expectNothing(device);
}

TEST(Refcount, ContextManagerStaysInUse) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(objectAt(device, event), ptr(MANAGER));
        freeBuffer(device, event);
        reply(device);
        expectNothing(device);
    });
    Device device;
    Payload payload({ handle(0) });
    callAndWait(device, carrying(handle(0), 0, payload));
}

TEST(Refcount, ProcessCanAcquireItsOwnObject) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.receive();
        freeBuffer(device, event);
        channel.send();
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    write(device, MBC_ENTER_LOOPER);
    write(device, MBC_ACQUIRE, ptr(OBJECT));
    service.send();
    service.receive();
    expectNothing(device);
    write(device, MBC_RELEASE, ptr(OBJECT));
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(Refcount, ExcessReleaseOfAnOwnObjectIsIgnored) {
    Device device(0);
    becomeManager(device);
    write(device, MBC_RELEASE, ptr(MANAGER));
    write(device,
          Commands().add(MBC_ACQUIRE, ptr(MANAGER)).add(MBC_RELEASE, ptr(MANAGER)));
    write(device, MBC_RELEASE, ptr(MANAGER));
    expectNothing(device);
}

TEST(Refcount, AcquireDoneWithoutAnAcquireFailsWithEINVAL) {
    Device device(0);
    IoResult result = device.write(
        Commands().add(MBC_EXIT_LOOPER).add(MBC_ACQUIRE_DONE, ptr(OBJECT)));
    EXPECT_EQ(result.error, EINVAL);
    EXPECT_EQ(result.writeConsumed, sizeof(std::uint32_t));
}

TEST(Refcount, AcquireDoneBeforeTheAcquireIsReadFailsWithEINVAL) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    EXPECT_EQ(device.write(commands).error, EINVAL);
    expectNext(device, MBR_ACQUIRE, MANAGER);
    write(device, commands);
}

TEST(Refcount, SecondAcquireDoneFailsWithEINVAL) {
    Device device(0);
    becomeManager(device);
    EXPECT_EQ(device.write(Commands().add(MBC_ACQUIRE_DONE, ptr(MANAGER))).error,
              EINVAL);
}

TEST(Refcount, AcquireDoneForSomethingElseFailsWithEINVAL) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    expectNext(device, MBR_ACQUIRE, MANAGER);
    for (const minib_object_ref &object :
         { ptr(OBJECT), handle(0), handle(MANAGER) }) {
        EXPECT_EQ(device.write(Commands().add(MBC_ACQUIRE_DONE, object)).error,
                  EINVAL);
    }
    write(device, MBC_ACQUIRE_DONE, ptr(MANAGER));
}

// The rejected transaction must not keep a reference to its good object.
TEST(Refcount, FailedTransactionDropsItsReferences) {
    Manager service(ownerUntilRelease);
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    minib_object_ref object = objectAt(device, event);
    Payload payload({ object, handle(1234) });
    callFails(device, carrying(handle(0), 0, payload), MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(object, 0));
    freeBuffer(device, event);
    service.receive();
}

TEST(Refcount, UnreadPayloadOfADeadProcessDropsItsReferences) {
    Manager service([](Device &, Channel &) {});
    Device device;
    write(device, MBC_ENTER_LOOPER);
    sendObject(device, MBC_TRANSACTION, handle(0));
    service.stop();
    auto events = expectInAnyOrder(device, { MBR_DEAD_REPLY, MBR_RELEASE });
    expectObject(events[1].object, ptr(OBJECT));
}
