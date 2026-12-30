// A process that dies while others send to it. Written knowing the driver, unlike
// most of the other tests: a failure is usually a kernel crash or a KASAN report,
// and not a failed expectation.
#include "Fixtures.h"

#include <algorithm>
#include <fcntl.h>
#include <linux/userfaultfd.h>
#include <memory>
#include <poll.h>
#include <random>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>

namespace {

using Clock = std::chrono::steady_clock;

// A test is killed after 20 seconds.
constexpr auto STRESS_TIME = std::chrono::seconds(12);
constexpr int CLIENTS = 4;

// Serves until it is killed.
void serveForever(Channel &ready) {
    Device device;
    becomeManager(device);
    ready.send();
    for (;;) {
        auto event = device.next();
        if (!event)
            continue;
        if (event->cmd == MBR_TRANSACTION) {
            minib_free_buffer buffer = { .buffer = event->transaction.buffer };
            device.write(Commands()
                             .add(MBC_FREE_BUFFER, buffer)
                             .add(MBC_REPLY, transaction({}, 0)));
        }
    }
}

// Calls the context manager over and over. Every result is fine, as it can be dead.
// Returns how many calls got a reply.
std::uint64_t callUntil(Clock::time_point end, const minib_transaction_data &td) {
    Device device(0);
    std::uint64_t replies = 0;
    while (Clock::now() < end) {
        device.write(Commands().add(MBC_TRANSACTION, td));
        std::uint32_t cmd = 0;
        while (cmd != MBR_REPLY && cmd != MBR_FAILED_REPLY &&
               cmd != MBR_DEAD_REPLY) {
            auto event = device.next();
            if (!event) {
                ADD_FAILURE() << "a call got no answer";
                return replies;
            }
            cmd = event->cmd;
        }
        replies += cmd == MBR_REPLY;
    }
    return replies;
}

// Clients call the context manager with td in a loop, while it is killed and
// restarted.
void stress(const minib_transaction_data &td) {
    auto end = Clock::now() + STRESS_TIME;
    Channel results;
    std::vector<std::unique_ptr<Process>> clients;
    for (int i = 0; i < CLIENTS; i++)
        clients.push_back(
            std::make_unique<Process>([&] { results.send(callUntil(end, td)); }));

    std::minstd_rand random(1);
    while (Clock::now() < end) {
        Channel ready;
        Process service(guarded([&] { serveForever(ready); }));
        ready.receive();
        std::this_thread::sleep_for(std::chrono::microseconds(random() % 20000));
        service.kill();
    }
    std::uint64_t replies = 0;
    for (auto &client : clients) {
        client->join();
        replies += results.receive();
    }
    // Otherwise it tested nothing.
    EXPECT_GT(replies, 0u);
}

} // namespace

// When the receiver turns out to be dead, the sender releases its payload, which it
// does between two locks. That takes longer with many objects in it. The receiver's
// exit must not destroy the buffer in the middle.
TEST(ExitRace, SenderReleasesItsPayload) {
    Payload payload({});
    for (int i = 0; i < 8192; i++)
        payload.add(handle(0));
    stress(carrying(handle(0), 0, payload));
}

// The receiver dies while the driver copies a payload into its buffer. The page of
// the payload is missing, so the copy waits in the middle until this test fills it
// in. By then the receiver's memory belongs to another buffer, which must not
// change.
TEST(ExitRace, PayloadIsNotCopiedIntoFreedMemory) {
    const std::size_t page = sysconf(_SC_PAGESIZE);
    // The kernel reuses freed pages first on the CPU that freed them.
    cpu_set_t cpu;
    CPU_ZERO(&cpu);
    CPU_SET(0, &cpu);
    ASSERT_EQ(sched_setaffinity(0, sizeof(cpu), &cpu), 0);
    Manager service([](Device &, Channel &) {});
    Device device;

    int uffd = syscall(SYS_userfaultfd, O_CLOEXEC);
    ASSERT_GE(uffd, 0) << std::strerror(errno);
    struct uffdio_api api = { .api = UFFD_API, .features = 0, .ioctls = 0 };
    ASSERT_EQ(::ioctl(uffd, UFFDIO_API, &api), 0) << std::strerror(errno);
    void *missing = mmap(nullptr, page, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(missing, MAP_FAILED);
    struct uffdio_register range = {};
    range.range = { .start = address(missing), .len = page };
    range.mode = UFFDIO_REGISTER_MODE_MISSING;
    ASSERT_EQ(::ioctl(uffd, UFFDIO_REGISTER, &range), 0) << std::strerror(errno);

    Thread sender([&] {
        minib_transaction_data td = transaction(handle(0), 0);
        td.buffer = address(missing);
        td.size = page;
        device.write(Commands().add(MBC_TRANSACTION, td));
    });
    struct pollfd fault = { .fd = uffd, .events = POLLIN, .revents = 0 };
    EXPECT_EQ(poll(&fault, 1, DEFAULT_TIMEOUT_MS), 1)
        << "the driver doesn't read the payload";

    service.kill();

    // Fills the buffer of this process with a payload, in new pages.
    becomeManager(device);
    std::vector<std::uint8_t> zeros(MAX_MAP_SIZE);
    write(device,
          Commands().add(MBC_TRANSACTION, transaction(handle(0), 0, zeros)));
    auto events =
        expectInAnyOrder(device, { MBR_TRANSACTION, MBR_TRANSACTION_COMPLETE });
    EXPECT_TRUE(device.payload(events[0].transaction) == zeros);

    // Lets the driver finish the copy.
    std::vector<std::uint8_t> data(page, 0xab);
    struct uffdio_copy copy = {};
    copy.dst = address(missing);
    copy.src = address(data.data());
    copy.len = page;
    EXPECT_EQ(::ioctl(uffd, UFFDIO_COPY, &copy), 0) << std::strerror(errno);
    sender.join();

    auto payload = device.payload(events[0].transaction);
    EXPECT_EQ(std::ranges::count(payload, 0xab), 0)
        << "bytes of another payload were overwritten";
    munmap(missing, page);
    ::close(uffd);
}
