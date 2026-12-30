#include "Fixtures.h"

#include <climits>
#include <sys/ioctl.h>

TEST(Ioctl, GetVersion) {
    Device device(0);
    minib_get_version version;
    std::memset(&version, 0xff, sizeof(version));
    ASSERT_EQ(device.ioctl(MINIB_GET_VERSION, &version), 0);
    EXPECT_EQ(version.abi_version, static_cast<__u32>(MINIB_ABI_VERSION));
    EXPECT_EQ(version.caps, 0u);
    EXPECT_EQ(version.drv_version, 0u);
    for (__u32 reserved : version.reserved)
        EXPECT_EQ(reserved, 0u);
}

TEST(Ioctl, PingAddsOne) {
    Device device(0);
    for (__u32 in : { 0u, 41u, UINT_MAX }) {
        minib_ping ping = { .in = in, .out = 7 };
        ASSERT_EQ(device.ioctl(MINIB_PING, &ping), 0);
        EXPECT_EQ(ping.out, in + 1);
    }
}

TEST(Ioctl, BadPointerFailsWithEFAULT) {
    Device device(0);
    GuardedPage page;
    for (void *bad :
         { static_cast<void *>(nullptr), static_cast<void *>(page.end()) }) {
        EXPECT_EQ(device.ioctl(MINIB_GET_VERSION, bad), EFAULT);
        EXPECT_EQ(device.ioctl(MINIB_PING, bad), EFAULT);
        EXPECT_EQ(device.ioctl(MINIB_SET_CTX_MANAGER, bad), EFAULT);
        EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, bad), EFAULT);
        EXPECT_EQ(device.ioctl(MINIB_GET_EXTENDED_ERROR, bad), EFAULT);
    }
}

TEST(Ioctl, ReadOnlyResultFailsWithEFAULT) {
    Device device(0);
    void *page = mmap(nullptr, sysconf(_SC_PAGESIZE), PROT_READ,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(page, MAP_FAILED);
    EXPECT_EQ(device.ioctl(MINIB_GET_VERSION, page), EFAULT);
    EXPECT_EQ(device.ioctl(MINIB_PING, page), EFAULT);
    EXPECT_EQ(device.ioctl(MINIB_GET_EXTENDED_ERROR, page), EFAULT);
}

TEST(Ioctl, UnknownFailsWithENOTTY) {
    Device device(0);
    std::uint64_t arg[16] = {};
    EXPECT_EQ(device.ioctl(_IO(MINIB_IOCTL_MAGIC, 3), arg), ENOTTY);
    EXPECT_EQ(device.ioctl(_IO(MINIB_IOCTL_MAGIC, 8), arg), ENOTTY);
    EXPECT_EQ(device.ioctl(_IO(MINIB_IOCTL_MAGIC, 255), arg), ENOTTY);
    EXPECT_EQ(device.ioctl(_IO('x', 1), arg), ENOTTY);
}

TEST(ContextManager, NeedsCapSysAdmin) {
    Process user(guarded([] {
        ASSERT_EQ(setresuid(1234, 1234, 1234), 0);
        Device device(0);
        EXPECT_EQ(setContextManager(device, ptr(MANAGER)), EPERM);
        callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    }));
}

TEST(ContextManager, BadObjectFailsWithEINVAL) {
    Device device(0);
    EXPECT_EQ(setContextManager(device, ptr(0)), EINVAL);
    EXPECT_EQ(setContextManager(device, handle(1)), EINVAL);
    EXPECT_EQ(setContextManager(device, { .ref = 1, .type = 2, .__pad = 0 }),
              EINVAL);
    EXPECT_EQ(setContextManager(device, { .ref = 1, .type = UINT_MAX, .__pad = 0 }),
              EINVAL);
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    EXPECT_EQ(setContextManager(device, ptr(MANAGER)), 0);
}

TEST(ContextManager, SecondFailsWithEBUSY) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(event.transaction.target, ptr(MANAGER));
        reply(device);
    });
    Device device;
    EXPECT_EQ(setContextManager(device, ptr(OBJECT)), EBUSY);
    // The first one still is the context manager.
    callAndWait(device, transaction(handle(0), 0));
}

TEST(ContextManager, SecondOfTheSameProcessFailsWithEBUSY) {
    Device device(0);
    becomeManager(device);
    EXPECT_EQ(setContextManager(device, ptr(MANAGER)), EBUSY);
    EXPECT_EQ(setContextManager(device, ptr(OBJECT)), EBUSY);
    expectNothing(device);
}

TEST(ContextManager, CallingThreadReadsTheAcquire) {
    Device device(0);
    Signal ready;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        ready.send();
        expectNothing(device);
    });
    ready.wait();
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    expectNext(device, MBR_ACQUIRE, MANAGER);
}

TEST(ExtendedError, IsZeroAtFirst) {
    Device device(0);
    EXPECT_EQ(device.extendedError(), 0);
}

TEST(ExtendedError, ReadingDoesNotClearIt) {
    Device device(0);
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    EXPECT_EQ(device.extendedError(), -ESRCH);
    EXPECT_EQ(device.extendedError(), -ESRCH);
}

TEST(ExtendedError, IsOfTheLastError) {
    Device device(0);
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    callFails(device, transaction(handle(1234), 0), MBR_FAILED_REPLY, EINVAL);
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
}

TEST(ExtendedError, IsPerThread) {
    Device device(0);
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    Thread other([&] {
        EXPECT_EQ(device.extendedError(), 0);
        callFails(device, transaction(handle(1234), 0), MBR_FAILED_REPLY, EINVAL);
    });
    other.join();
    EXPECT_EQ(device.extendedError(), -ESRCH);
}

TEST(ExtendedError, IsOfAReplyThatFailsAfterAnotherError) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.send();
    });
    Device device;
    call(device, transaction(handle(0), 0));
    service.receive();
    callFails(device, transaction(handle(0), 0), MBR_FAILED_REPLY, EPROTO);
    service.kill();
    expectError(device, MBR_DEAD_REPLY, ESRCH);
}

TEST(ReturnFromLooper, WakesABlockedRead) {
    Device device(0);
    std::atomic<pid_t> tid = 0;
    Thread reader([&] {
        tid = gettid();
        IoResult result = device.read();
        EXPECT_EQ(result.error, 0);
        EXPECT_EQ(result.readConsumed, 0u);
        EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
    });
    waitUntilAsleep(tid);
    EXPECT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
}

TEST(ReturnFromLooper, MakesTheNextReadReturn) {
    Device device(0);
    write(device, MBC_ENTER_LOOPER);
    ASSERT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    IoResult result = device.read();
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, 0u);
    EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
}

TEST(ReturnFromLooper, IsUsedUpByAWrite) {
    Device device(0);
    write(device, MBC_ENTER_LOOPER);
    ASSERT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    write(device, MBC_ENTER_LOOPER);
    EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
}

TEST(ReturnFromLooper, SeveralCountAsOne) {
    Device device(0);
    write(device, MBC_ENTER_LOOPER);
    for (int i = 0; i < 3; i++)
        ASSERT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    IoResult result = device.read();
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, 0u);
    EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
}

TEST(ReturnFromLooper, WakesEveryThread) {
    Device device(0);
    std::atomic<pid_t> tids[3] = {};
    auto body = [&](int i, bool looper) {
        if (looper)
            write(device, MBC_ENTER_LOOPER);
        tids[i] = gettid();
        EXPECT_EQ(device.read().error, 0);
    };
    Thread first([&] { body(0, true); });
    Thread second([&] { body(1, true); });
    Thread third([&] { body(2, false); });
    for (auto &tid : tids)
        waitUntilAsleep(tid);
    EXPECT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
}

TEST(ReturnFromLooper, DoesNotAffectThreadsThatDidNotUseTheDevice) {
    Device device(0);
    ASSERT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    Thread late([&] { EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT); });
}

TEST(ReturnFromLooper, DoesNotAffectOtherProcesses) {
    Peer other([](Device &device, Channel &channel) {
        write(device, MBC_ENTER_LOOPER);
        channel.send();
        channel.receive();
        EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
    });
    other.receive();
    Device device(0);
    EXPECT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    other.send();
}

TEST(ReturnFromLooper, CallerCanReadItsReplyAfterwards) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device, transaction({}, 5));
    });
    Device device;
    call(device, transaction(handle(0), 0));
    ASSERT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    IoResult result = device.read();
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, 0u);
    service.send();
    EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 5u);
}

TEST(ReturnFromLooper, DoesNotLoseCommands) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    ASSERT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    expectNext(device, MBR_ACQUIRE, MANAGER);
}

TEST(ReturnFromLooper, WakesAReadThatWaitsForAReply) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device, transaction({}, 5));
    });
    Device device;
    std::atomic<pid_t> tid = 0;
    Thread caller([&] {
        call(device, transaction(handle(0), 0));
        tid = gettid();
        IoResult result = device.read();
        EXPECT_EQ(result.error, 0);
        EXPECT_EQ(result.readConsumed, 0u);
        service.send();
        EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 5u);
    });
    waitUntilAsleep(tid);
    EXPECT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
}
