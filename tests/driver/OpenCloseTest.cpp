#include "Fixtures.h"

#include <csignal>
#include <grp.h>
#include <sys/ioctl.h>

namespace {

void expectCanOpen() {
    int fd = tryOpen();
    EXPECT_GE(fd, 0) << std::strerror(-fd);
    if (fd >= 0)
        ::close(fd);
}

void expectReadReturnsOnce(const Device &device) {
    IoResult result = device.read();
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, 0u);
    EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
}

} // namespace

TEST(Open, AnyUserCanOpen) {
    Process user([] {
        ASSERT_EQ(setgroups(0, nullptr), 0);
        ASSERT_EQ(setresgid(1234, 1234, 1234), 0);
        ASSERT_EQ(setresuid(1234, 1234, 1234), 0);
        expectCanOpen();
    });
}

TEST(Open, SecondOpenFailsWithEBUSY) {
    Device device;
    EXPECT_EQ(tryOpen(), -EBUSY);
}

TEST(Open, FailedOpenDoesNotAffectTheFirst) {
    Device device(0);
    ASSERT_EQ(tryOpen(), -EBUSY);
    minib_ping ping = { .in = 1, .out = 0 };
    EXPECT_EQ(device.ioctl(MINIB_PING, &ping), 0);
    EXPECT_EQ(ping.out, 2u);
}

TEST(Open, SeveralProcessesCanOpen) {
    Peer other([](Device &, Channel &) {});
    Device device;
}

TEST(Close, CanOpenAndMapAgain) {
    {
        Device device;
    }
    Device device;
}

TEST(Close, CopyOfTheFdKeepsTheConnection) {
    Device device(0);
    int copy = dup(device.fd());
    ASSERT_GE(copy, 0);
    device.close();
    EXPECT_EQ(tryOpen(), -EBUSY);
    minib_ping ping = { .in = 1, .out = 0 };
    EXPECT_EQ(::ioctl(copy, MINIB_PING, &ping), 0);
    EXPECT_EQ(ping.out, 2u);
    ::close(copy);
    expectCanOpen();
}

TEST(Close, MappingKeepsTheConnection) {
    Device device;
    device.close();
    EXPECT_EQ(tryOpen(), -EBUSY);
    device.unmap();
    expectCanOpen();
}

TEST(Close, UnmappingDoesNotCloseTheConnection) {
    Device device;
    device.unmap();
    EXPECT_EQ(tryOpen(), -EBUSY);
    device.close();
    expectCanOpen();
}

TEST(Close, MappingKeepsTheContextManager) {
    Manager service([](Device &device, Channel &channel) {
        device.close();
        channel.send();
        channel.receive();
        device.unmap();
        channel.send();
    });
    service.receive();
    Device device;
    EXPECT_EQ(setContextManager(device, ptr(OBJECT)), EBUSY);
    call(device, transaction(handle(0), 0));
    expectNothing(device);
    service.send();
    service.receive();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
    EXPECT_EQ(setContextManager(device, ptr(OBJECT)), 0);
}

TEST(Close, FdInForkedChildKeepsTheConnection) {
    Channel gate;
    Process owner(guarded([&] {
        Device device;
        becomeManager(device);
        // Not a Process, because this one exits before its child does.
        if (fork() == 0) {
            gate.receive(10000);
            _exit(0);
        }
    }));
    owner.join();

    Device device;
    EXPECT_EQ(setContextManager(device, ptr(OBJECT)), EBUSY);
    call(device, transaction(handle(0), 0));
    expectNothing(device);
    gate.send();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

TEST(Close, ClosingACopyMakesTheNextReadReturn) {
    Device device(0);
    write(device, MBC_ENTER_LOOPER);
    ::close(dup(device.fd()));
    expectReadReturnsOnce(device);
}

TEST(Close, ClosingACopyWakesABlockedRead) {
    Device device(0);
    int copy = dup(device.fd());
    std::atomic<pid_t> tid = 0;
    Thread reader([&] {
        tid = gettid();
        expectReadReturnsOnce(device);
    });
    waitUntilAsleep(tid);
    ::close(copy);
}

TEST(Close, ExitOfForkedChildMakesReadsReturn) {
    Device device(0);
    write(device, MBC_ENTER_LOOPER);
    Process child([] {});
    child.join();
    expectReadReturnsOnce(device);
}

TEST(Close, ClosingACopyChangesNothingElse) {
    Manager service([](Device &device, Channel &channel) {
        ::close(dup(device.fd()));
        channel.send();
        // Still a looper of the context manager.
        expectNext(device, MBR_TRANSACTION);
        reply(device);
    });
    service.receive();
    Device device;
    callAndWait(device, transaction(handle(0), 0));
}

TEST(Close, BlockedReadDoesNotKeepTheConnection) {
    Device device(0);
    std::atomic<pid_t> tid = 0;
    Thread reader([&] {
        tid = gettid();
        EXPECT_EQ(device.read().error, 0);
    });
    waitUntilAsleep(tid);
    device.close();
    reader.join();
    expectCanOpen();
}

TEST(Close, CallerOfAnUnreadTransactionGetsDeadReply) {
    Manager service([](Device &, Channel &) {});
    Device device;
    call(device, transaction(handle(0), 0));
    service.stop();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

TEST(Close, CallerOfATransactionInProgressGetsDeadReply) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.send();
    });
    Device device;
    call(device, transaction(handle(0), 0));
    service.receive();
    service.stop();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

namespace {

// Takes an object, and calls it while it handles the next transaction.
void callTheNext(Device &device, Channel &channel) {
    minib_object_ref object = takeObject(device);
    expectNext(device, MBR_TRANSACTION);
    call(device, transaction(object, 0));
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

// The process dies while it waits for a reply itself. A chain of calls ends from
// its last one, so its caller waits for that too.
TEST(Close, CallerWaitsForTheNestedCallOfADeadProcess) {
    Manager middle(callTheNext);
    Peer last(giveObjectAndReplyLater);
    last.receive();
    Device device;
    call(device, transaction(handle(0), 0));
    middle.receive();
    last.receive();
    middle.kill();
    expectNothing(device);
    last.send();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
    expectNothing(device);
}

TEST(Close, CallerGetsDeadReplyWhenTheWholeChainIsDead) {
    Manager middle(callTheNext);
    Peer last(giveObjectAndReplyLater);
    last.receive();
    Device device;
    call(device, transaction(handle(0), 0));
    middle.receive();
    last.receive();
    middle.kill();
    last.kill();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

// Without waiting for the process to exit.
TEST(Close, ContextManagerIsGoneOnceTheDeadReplyIsRead) {
    Device device;
    for (int i = 0; i < 20; i++) {
        Process service(guarded([] {
            Device own;
            becomeManager(own);
            expectNext(own, MBR_TRANSACTION);
            ::kill(getpid(), SIGKILL);
        }));
        // Until there is a context manager. The error of a call without one is an
        // MBR_DEAD_REPLY too, but comes without an MBR_TRANSACTION_COMPLETE.
        for (;;) {
            write(device,
                  Commands().add(MBC_TRANSACTION, transaction(handle(0), 0)));
            auto event = device.next();
            ASSERT_TRUE(event);
            if (event->cmd == MBR_TRANSACTION_COMPLETE)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expectNext(device, MBR_DEAD_REPLY);
        // As this process never dies, check with one that does.
        Process next(guarded([] {
            Device own(0);
            EXPECT_EQ(setContextManager(own, ptr(OBJECT)), 0);
        }));
        next.join();
        service.kill();
    }
}

TEST(Close, KilledProcessIsDead) {
    Manager service([](Device &, Channel &) {});
    Device device;
    call(device, transaction(handle(0), 0));
    service.kill();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

TEST(Close, ReleasesHandles) {
    Peer client([](Device &device, Channel &channel) {
        channel.receive();
        Event event = callAndWait(device, transaction(handle(0), 0));
        write(device, MBC_ACQUIRE, objectAt(device, event));
        freeBuffer(device, event);
        channel.send();
    });
    Device device;
    becomeManager(device);
    client.send();
    expectNext(device, MBR_TRANSACTION);
    replyObject(device);
    client.receive();
    expectNothing(device);
    client.stop();
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(Close, ReleasesHandlesInPayloadsThatWereNotFreed) {
    Peer client([](Device &device, Channel &channel) {
        channel.receive();
        callAndWait(device, transaction(handle(0), 0));
        channel.send();
    });
    Device device;
    becomeManager(device);
    client.send();
    expectNext(device, MBR_TRANSACTION);
    replyObject(device);
    client.receive();
    client.kill();
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(Close, ReleasesHandlesInPayloadsThatWereNotRead) {
    Peer client([](Device &device, Channel &channel) {
        channel.receive();
        call(device, transaction(handle(0), 0));
    });
    Device device;
    becomeManager(device);
    client.send();
    expectNext(device, MBR_TRANSACTION);
    replyObject(device);
    expectNothing(device);
    client.kill();
    expectNext(device, MBR_RELEASE, OBJECT);
}

TEST(Close, StopsBeingTheContextManager) {
    Manager service([](Device &, Channel &) {});
    Device device;
    ASSERT_EQ(setContextManager(device, ptr(OBJECT)), EBUSY);
    service.stop();
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    EXPECT_EQ(setContextManager(device, ptr(OBJECT)), 0);
}
