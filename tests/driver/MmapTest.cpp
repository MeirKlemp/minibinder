#include "Fixtures.h"

#include <csignal>
#include <sys/wait.h>

namespace {

const std::size_t PAGE = sysconf(_SC_PAGESIZE);

// Maps, and returns 0 or a positive errno. A successful mapping stays.
int tryMap(const Device &device, std::size_t size, int prot = PROT_READ,
           int flags = MAP_PRIVATE, off_t offset = 0) {
    void *base = mmap(nullptr, size, prot, flags, device.fd(), offset);
    return base == MAP_FAILED ? errno : 0;
}

} // namespace

TEST(Mmap, OneMegabyteIsAllowed) {
    Device device(0);
    EXPECT_EQ(tryMap(device, MAX_MAP_SIZE), 0);
}

TEST(Mmap, OnePageIsAllowed) {
    Device device(0);
    EXPECT_EQ(tryMap(device, PAGE), 0);
}

TEST(Mmap, MoreThanOneMegabyteFailsWithEINVAL) {
    Device device(0);
    EXPECT_EQ(tryMap(device, MAX_MAP_SIZE + 1), EINVAL);
    EXPECT_EQ(tryMap(device, MAX_MAP_SIZE + PAGE), EINVAL);
}

TEST(Mmap, OffsetFailsWithEINVAL) {
    Device device(0);
    EXPECT_EQ(tryMap(device, PAGE, PROT_READ, MAP_PRIVATE, PAGE), EINVAL);
}

TEST(Mmap, WritableFailsWithEPERM) {
    Device device(0);
    EXPECT_EQ(tryMap(device, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE), EPERM);
    EXPECT_EQ(tryMap(device, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED), EPERM);
    EXPECT_EQ(tryMap(device, PAGE, PROT_WRITE, MAP_SHARED), EPERM);
}

TEST(Mmap, WorksAfterAFailedAttempt) {
    Device device(0);
    ASSERT_EQ(tryMap(device, MAX_MAP_SIZE + PAGE), EINVAL);
    ASSERT_EQ(tryMap(device, PAGE, PROT_READ | PROT_WRITE), EPERM);
    EXPECT_EQ(tryMap(device, PAGE), 0);
}

TEST(Mmap, CannotBeMadeWritable) {
    Device device;
    void *base = const_cast<std::uint8_t *>(device.at(0));
    EXPECT_EQ(mprotect(base, PAGE, PROT_READ | PROT_WRITE), -1);
    EXPECT_EQ(mprotect(base, MAX_MAP_SIZE, PROT_WRITE), -1);
}

TEST(Mmap, SharedMappingCannotBeMadeWritable) {
    Device device(0);
    void *base = mmap(nullptr, PAGE, PROT_READ, MAP_SHARED, device.fd(), 0);
    ASSERT_NE(base, MAP_FAILED);
    EXPECT_EQ(mprotect(base, PAGE, PROT_READ | PROT_WRITE), -1);
}

TEST(Mmap, SecondMapFailsWithEBUSY) {
    Device device;
    EXPECT_EQ(tryMap(device, PAGE), EBUSY);
}

TEST(Mmap, MapAfterUnmapFailsWithEBUSY) {
    Device device;
    device.unmap();
    EXPECT_EQ(tryMap(device, PAGE), EBUSY);
}

TEST(Mmap, ReadingAnUnusedPageRaisesSIGBUS) {
    pid_t pid = fork();
    if (pid == 0) {
        Device device;
        (void)*const_cast<const volatile std::uint8_t *>(device.at(0));
        _exit(0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(pid, &status, 0), pid);
    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGBUS);
}

TEST(Mmap, UnmappedReceiverGetsOnlyEmptyTransactions) {
    Manager service(
        [](Device &device, Channel &) {
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.code, 2u);
            EXPECT_EQ(event.transaction.size, 0u);
            reply(device);
        },
        0);
    Device device;
    std::vector<std::uint8_t> data(1);
    callFails(device, transaction(handle(0), 1, data), MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(handle(0), 2));
}

TEST(Mmap, ReceiverGetsOnlyEmptyTransactionsAfterUnmap) {
    Manager service([](Device &device, Channel &channel) {
        device.unmap();
        channel.send();
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_EQ(event.transaction.code, 2u);
        reply(device);
    });
    service.receive();
    Device device;
    std::vector<std::uint8_t> data(1);
    callFails(device, transaction(handle(0), 1, data), MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(handle(0), 2));
}

TEST(Mmap, CallerGetsOnlyEmptyRepliesUnlessMapped) {
    Manager service([](Device &device, Channel &) {
        auto data = pattern(1);
        expectNext(device, MBR_TRANSACTION);
        reply(device, transaction({}, 0, data));
        expectNext(device, MBR_TRANSACTION);
        reply(device);
    });
    Device device(0);
    call(device, transaction(handle(0), 0));
    expectError(device, MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(handle(0), 0));
}

// The caller unmaps while the service already works on the reply.
TEST(Mmap, CallerGetsOnlyEmptyRepliesAfterUnmap) {
    Manager service([](Device &device, Channel &channel) {
        auto data = pattern(100);
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device, transaction({}, 0, data));
        expectNext(device, MBR_TRANSACTION);
        reply(device);
    });
    Device device;
    call(device, transaction(handle(0), 0));
    device.unmap();
    service.send();
    expectError(device, MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(handle(0), 0));
}

TEST(Mmap, FreeingAfterUnmapDropsTheReferences) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.receive();
        device.unmap();
        freeBuffer(device, event);
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_REPLY);
    write(device, MBC_ENTER_LOOPER);
    service.send();
    expectNext(device, MBR_RELEASE, OBJECT);
}
