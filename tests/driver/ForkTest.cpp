// A forked child that uses the inherited fd, on purpose.
#include "Fixtures.h"

#include <sys/ioctl.h>

TEST(Fork, ChildCanUseTheInheritedFd) {
    Device device;
    Process child([&] {
        minib_get_version version = {};
        EXPECT_EQ(device.ioctl(MINIB_GET_VERSION, &version), 0);
        EXPECT_EQ(version.abi_version, static_cast<__u32>(MINIB_ABI_VERSION));
        minib_ping ping = { .in = 1, .out = 0 };
        EXPECT_EQ(device.ioctl(MINIB_PING, &ping), 0);
        EXPECT_EQ(ping.out, 2u);
        EXPECT_EQ(device.extendedError(), 0);
        EXPECT_EQ(device.write(Commands().add(MBC_ENTER_LOOPER)).error, 0);
        EXPECT_EQ(device.read(256, QUIET_MS).error, ETIMEDOUT);
        EXPECT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
        EXPECT_EQ(device.ioctl(MINIB_THREAD_EXIT), 0);
    });
}

TEST(Fork, ChildCanOpenItsOwnConnection) {
    Device device;
    Process child([] {
        int fd = tryOpen();
        ASSERT_GE(fd, 0) << std::strerror(-fd);
        minib_ping ping = { .in = 1, .out = 0 };
        EXPECT_EQ(::ioctl(fd, MINIB_PING, &ping), 0);
        EXPECT_EQ(ping.out, 2u);
        void *base = mmap(nullptr, MAX_MAP_SIZE, PROT_READ, MAP_PRIVATE, fd, 0);
        EXPECT_NE(base, MAP_FAILED) << std::strerror(errno);
    });
}

// Objects of the parent's connection are unknown to it.
TEST(Fork, OwnConnectionOfTheChildIsSeparate) {
    Device device;
    becomeManager(device);
    Process child(guarded([&] {
        Device own;
        callFails(own, transaction(ptr(MANAGER), 0), MBR_FAILED_REPLY, EINVAL);
    }));
}

TEST(Fork, ChildCanBeALooperOfTheConnection) {
    Manager service([](Device &device, Channel &channel) {
        write(device, MBC_EXIT_LOOPER);
        Process child(guarded([&] {
            write(device, MBC_ENTER_LOOPER);
            channel.send();
            Event event = expectNext(device, MBR_TRANSACTION);
            expectObject(event.transaction.target, ptr(MANAGER));
            EXPECT_EQ(event.transaction.code, 3u);
            reply(device, transaction({}, 4));
        }));
    });
    service.receive();
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 3));
    EXPECT_EQ(event.transaction.code, 4u);
}

TEST(Fork, ChildSharesHandlesAndSendsAsTheOwner) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        replyObject(device);
        Event event = expectNext(device, MBR_TRANSACTION);
        expectObject(event.transaction.target, ptr(OBJECT));
        EXPECT_EQ(event.transaction.sender_pid, event.transaction.code);
        reply(device);
    });
    Device device;
    minib_object_ref object = lookUp(device);
    auto owner = static_cast<std::uint32_t>(getpid());
    Process child(
        guarded([&] { callAndWait(device, transaction(object, owner)); }));
}

TEST(Fork, ChildSendsWithItsOwnUser) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_EQ(event.transaction.sender_pid, event.transaction.code);
        EXPECT_EQ(event.transaction.sender_euid, 1234u);
        reply(device);
    });
    Device device;
    auto owner = static_cast<std::uint32_t>(getpid());
    Process child(guarded([&] {
        ASSERT_EQ(setresuid(1234, 1234, 1234), 0);
        callAndWait(device, transaction(handle(0), owner));
    }));
}

// An object that the parent sent belongs to the child too.
TEST(Fork, ChildSharesObjects) {
    Device device;
    becomeManager(device);
    Process child(guarded([&] {
        call(device, transaction(ptr(MANAGER), 6));
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_EQ(event.transaction.code, 6u);
        expectObject(event.transaction.target, ptr(MANAGER));
    }));
}

TEST(Fork, ChildCanFreePayloadsOfTheConnection) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        replyObject(device);
        channel.receive();
        expectNext(device, MBR_RELEASE, OBJECT);
        channel.send();
    });
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    Process child(guarded([&] { freeBuffer(device, event); }));
    child.join();
    service.send();
    service.receive();
}

TEST(Fork, ExitOfTheChildDoesNotCloseTheConnection) {
    Manager service([](Device &device, Channel &) {
        {
            Process child(guarded([&] { write(device, MBC_EXIT_LOOPER); }));
        }
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_EQ(device.payload(event.transaction), pattern(100));
        freeBuffer(device, event);
        reply(device);
    });
    Device device;
    auto data = pattern(100);
    callAndWait(device, transaction(handle(0), 0, data));
}

// The connection stays usable through the child alone.
TEST(Fork, ChildCanServeAfterTheOwnerExited) {
    Channel ready;
    Process owner(guarded([&] {
        Device device;
        becomeManager(device);
        // Not a Process, because this one exits before its child does.
        if (fork() == 0) {
            guarded([&] {
                write(device, MBC_ENTER_LOOPER);
                ready.receive(10000);
                expectNext(device, MBR_TRANSACTION);
                reply(device, transaction({}, 8));
            })();
            _exit(0);
        }
    }));
    owner.join();
    Device device;
    call(device, transaction(handle(0), 0));
    ready.send();
    Event event = expectNext(device, MBR_REPLY);
    EXPECT_EQ(event.transaction.code, 8u);
}

TEST(Fork, ChildCannotMapThroughTheInheritedFd) {
    Device device(0);
    auto tryMap = [&] {
        void *base = mmap(nullptr, 4096, PROT_READ, MAP_PRIVATE, device.fd(), 0);
        return base == MAP_FAILED ? errno : 0;
    };
    Process child([&] { EXPECT_EQ(tryMap(), EINVAL); });
    child.join();
    EXPECT_EQ(tryMap(), 0);
}

TEST(Fork, ChildDoesNotInheritTheMapping) {
    Device device;
    void *base = const_cast<std::uint8_t *>(device.at(0));
    // msync fails with ENOMEM if the address isn't mapped.
    ASSERT_EQ(msync(base, 4096, MS_ASYNC), 0);
    Process child([&] {
        EXPECT_EQ(msync(base, 4096, MS_ASYNC), -1);
        EXPECT_EQ(errno, ENOMEM);
    });
}
