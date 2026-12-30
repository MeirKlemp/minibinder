#include "Fixtures.h"

namespace {

void threadExit(const Device &device) {
    EXPECT_EQ(device.ioctl(MINIB_THREAD_EXIT), 0);
}

} // namespace

TEST(ThreadExit, SucceedsForAThreadThatNeverUsedTheDevice) {
    Device device(0);
    threadExit(device);
    threadExit(device);
}

TEST(ThreadExit, CallerOfTheTransactionInProgressGetsDeadReply) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        threadExit(device);
        // It has nothing to answer now.
        write(device, Commands().add(MBC_REPLY, transaction({}, 0)));
        expectError(device, MBR_FAILED_REPLY, EINVAL);
    });
    Device device;
    call(device, transaction(handle(0), 0));
    expectError(device, MBR_DEAD_REPLY, ESRCH);
    expectNothing(device);
}

// The service's thread called the client back before it exits.
TEST(ThreadExit, CallerWaitsForTheNestedReply) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        call(device, transaction(objectAt(device, event), 0));
        threadExit(device);
        channel.send();
        expectNothing(device);
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_TRANSACTION);
    service.receive();
    expectNothing(device);
    reply(device);
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

namespace {

// Calls the object that it took from another process, and exits the thread while it
// waits.
void exitWhileCalling(Device &device, Channel &channel) {
    minib_object_ref object = takeObject(device);
    expectNext(device, MBR_TRANSACTION);
    call(device, transaction(object, 0));
    threadExit(device);
    channel.send();
}

void giveObjectAndReplyLater(Device &device, Channel &channel) {
    giveObject(device);
    write(device, MBC_ENTER_LOOPER);
    channel.send();
    expectNext(device, MBR_TRANSACTION);
    channel.send();
    channel.receive();
    reply(device);
}

} // namespace

TEST(ThreadExit, CallerWaitsUntilTheReplyOfAThirdProcess) {
    Manager middle(exitWhileCalling);
    Peer last(giveObjectAndReplyLater);
    last.receive();
    Device device;
    call(device, transaction(handle(0), 0));
    middle.receive();
    last.receive();
    expectNothing(device);
    last.send();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

TEST(ThreadExit, CallerWaitsUntilTheCallToAThirdProcessFails) {
    Manager middle(exitWhileCalling);
    Peer last(giveObjectAndReplyLater);
    last.receive();
    Device device;
    call(device, transaction(handle(0), 0));
    middle.receive();
    last.receive();
    expectNothing(device);
    last.kill();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

TEST(ThreadExit, UnreadCallbackGetsDeadReplyAndTheReplyIsDropped) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        // To the client's waiting thread, which exits without reading it.
        channel.receive();
        call(device, transaction(objectAt(device, event), 0));
        channel.send();
        expectError(device, MBR_DEAD_REPLY, ESRCH);
        reply(device);
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    service.send();
    service.receive();
    threadExit(device);
    expectNothing(device);
}

TEST(ThreadExit, ReplyIsDroppedButStillCompletes) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        auto data = pattern(100);
        reply(device, transaction({}, 1, data));
        expectNext(device, MBR_TRANSACTION);
        reply(device, transaction({}, 2));
    });
    Device device;
    call(device, transaction(handle(0), 0));
    threadExit(device);
    service.send();
    // The thread can call again, and gets only the reply of that.
    Event event = callAndWait(device, transaction(handle(0), 0));
    EXPECT_EQ(event.transaction.code, 2u);
}

TEST(ThreadExit, UnreadReplyIsDropped) {
    Manager service([](Device &device, Channel &channel) {
        auto data = pattern(3000);
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device, transaction({}, 1, data));
        channel.send();
    });
    Device device;
    call(device, transaction(handle(0), 0));
    service.send();
    service.receive();
    threadExit(device);
    expectNothing(device);
}

TEST(ThreadExit, UnreadAcquireGoesToALooper) {
    Device device(0);
    Thread setter([&] {
        EXPECT_EQ(setContextManager(device, ptr(MANAGER)), 0);
        threadExit(device);
    });
    setter.join();
    write(device, MBC_ENTER_LOOPER);
    expectNext(device, MBR_ACQUIRE, MANAGER);
    write(device, MBC_ACQUIRE_DONE, ptr(MANAGER));
}

TEST(ThreadExit, UnreadAcquireWakesABlockedLooper) {
    Device device(0);
    std::atomic<pid_t> tid = 0;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        tid = gettid();
        expectNext(device, MBR_ACQUIRE, MANAGER);
        write(device, MBC_ACQUIRE_DONE, ptr(MANAGER));
    });
    waitUntilAsleep(tid);
    EXPECT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    threadExit(device);
}

TEST(ThreadExit, UnreadReleaseGoesToALooper) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.receive();
        freeBuffer(device, event);
        channel.send();
    });
    Device device;
    Thread sender([&] {
        Payload payload({ ptr(OBJECT) });
        write(device,
              Commands().add(MBC_TRANSACTION, carrying(handle(0), 0, payload)));
        expectNext(device, MBR_ACQUIRE, OBJECT);
        expectNext(device, MBR_TRANSACTION_COMPLETE);
        expectNext(device, MBR_REPLY);
        service.send();
        service.receive();
        write(device, MBC_ACQUIRE_DONE, ptr(OBJECT));
        EXPECT_EQ(device.ioctl(MINIB_THREAD_EXIT), 0);
    });
    sender.join();
    write(device, MBC_ENTER_LOOPER);
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(ThreadExit, PayloadsStayAndAnotherThreadCanFreeThem) {
    Manager service([](Device &device, Channel &channel) {
        write(device, MBC_EXIT_LOOPER);
        Event event;
        Thread worker([&] {
            write(device, MBC_ENTER_LOOPER);
            event = expectNext(device, MBR_TRANSACTION);
            reply(device);
            threadExit(device);
        });
        worker.join();
        channel.receive();
        objectAt(device, event);
        freeBuffer(device, event);
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    write(device, MBC_ENTER_LOOPER);
    expectNothing(device);
    service.send();
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(ThreadExit, StopsBeingALooper) {
    Manager service([](Device &device, Channel &channel) {
        threadExit(device);
        channel.send();
        channel.receive();
        expectNothing(device);
        write(device, MBC_ENTER_LOOPER);
        expectNext(device, MBR_TRANSACTION);
        reply(device);
    });
    service.receive();
    Device device;
    call(device, transaction(handle(0), 0));
    service.send();
    expectNext(device, MBR_REPLY);
}

TEST(ThreadExit, OtherLoopersTakeTheNextTransactions) {
    Manager service([](Device &device, Channel &channel) {
        Thread looper([&] {
            write(device, MBC_ENTER_LOOPER);
            channel.send();
            expectNext(device, MBR_TRANSACTION);
            reply(device);
        });
        threadExit(device);
        looper.join();
    });
    service.receive();
    Device device;
    callAndWait(device, transaction(handle(0), 0));
}

TEST(ThreadExit, StartsOverWithoutAnExtendedError) {
    Device device(0);
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    threadExit(device);
    EXPECT_EQ(device.extendedError(), 0);
}

TEST(ThreadExit, DoesNotAffectOtherThreads) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device);
    });
    Device device;
    call(device, transaction(handle(0), 0));
    Thread other([&] {
        write(device, MBC_ENTER_LOOPER);
        threadExit(device);
    });
    other.join();
    service.send();
    expectNext(device, MBR_REPLY);
}
