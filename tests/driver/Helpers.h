#ifndef MINIBINDER_TESTS_HELPERS_H_
#define MINIBINDER_TESTS_HELPERS_H_

// Thin helpers over the raw driver interface, without libminibinder. They don't
// check what the driver does, that is up to the tests.
//
// Every test runs in its own process, as root, and is killed after 20 seconds.

#include <uapi/minibinder.h>
#include <uapi/minibinder_flags.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include <sys/types.h>

inline constexpr int DEFAULT_TIMEOUT_MS = 3000;
inline constexpr std::size_t MAX_MAP_SIZE = 1024 * 1024;

// The commands (MBC_*) to write in one ioctl.
class Commands {
  public:
    Commands &add(std::uint32_t cmd);
    template <class T> Commands &add(std::uint32_t cmd, const T &arg) {
        static_assert(std::is_trivially_copyable_v<T>);
        add(cmd);
        return raw(&arg, sizeof(arg));
    }
    // Any bytes, for malformed input.
    Commands &raw(const void *data, std::size_t size);

    std::vector<std::uint8_t> bytes;
};

// One command (MBR_*) that was read. Only the member that belongs to cmd is set.
struct Event {
    std::uint32_t cmd = 0;
    minib_transaction_data transaction = {};
    minib_object_ref object = {};
};

// For test failure messages, "MBR_REPLY" and so on.
std::string eventName(std::uint32_t cmd);

struct IoResult {
    int error = 0; // 0 or a positive errno. ETIMEDOUT if it was still blocked.
    std::uint32_t writeConsumed = 0;
    std::uint32_t readConsumed = 0;
    std::vector<Event> events;
};

// An open /dev/minibinder. The driver keeps state per thread, so what a method does
// depends on the thread that calls it. Safe to use from several threads.
class Device {
  public:
    // Opens the device, and maps mapSize bytes unless it's 0. Fails the test if it
    // can't.
    explicit Device(std::size_t mapSize = MAX_MAP_SIZE);
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    int fd() const {
        return mFd;
    }
    // Close the fd or unmap the buffer early.
    void close();
    void unmap();

    // Where a received payload is. Only valid until it is freed.
    const std::uint8_t *at(std::uint64_t buffer) const {
        return mBase + buffer;
    }
    std::vector<std::uint8_t> payload(const minib_transaction_data &td) const;

    // Any ioctl. Returns 0 or a positive errno.
    int ioctl(unsigned long request, void *arg = nullptr) const;

    // One MINIB_WRITE_READ. Interrupts the ioctl if it blocks for longer than the
    // timeout.
    IoResult writeRead(const Commands &commands, std::uint32_t readSize,
                       int timeoutMs = DEFAULT_TIMEOUT_MS) const;
    IoResult write(const Commands &commands) const;
    IoResult read(std::uint32_t readSize = MINIB_MAX_WRITE_READ_SIZE,
                  int timeoutMs = DEFAULT_TIMEOUT_MS) const;

    // The calling thread's next event. Reads when it has none left from the last
    // read, and skips empty reads. nullopt on a timeout, or on an error, which also
    // fails the test. Don't mix with read(), which doesn't know about events left
    // here.
    std::optional<Event> next(int timeoutMs = DEFAULT_TIMEOUT_MS) const;

    // MINIB_GET_EXTENDED_ERROR, as the driver returns it: a negative errno or 0.
    int extendedError() const;

  private:
    int mFd = -1;
    const std::uint8_t *mBase = nullptr;
    std::size_t mSize = 0;
};

// Opens the device without any checks. Returns the fd or a negative errno.
int tryOpen();

minib_object_ref ptr(std::uint64_t pointer);
minib_object_ref handle(std::uint64_t number);

// A transaction or reply that carries data and offsets, which must outlive its use.
minib_transaction_data transaction(minib_object_ref target, std::uint32_t code,
                                   const std::vector<std::uint8_t> &data = {},
                                   const std::vector<std::uint32_t> &offsets = {});

// Values between processes, with SOCK_SEQPACKET. Create it before the Process.
class Channel {
  public:
    Channel();
    ~Channel();
    Channel(const Channel &) = delete;
    Channel &operator=(const Channel &) = delete;

    // The process that created the channel is one side, and its children are the
    // other.
    void send(std::uint64_t value = 0);
    // Fails the test on a timeout.
    std::uint64_t receive(int timeoutMs = DEFAULT_TIMEOUT_MS);

  private:
    int end() const;
    int mFds[2];
    pid_t mOwner;
};

// Runs body in a forked process. Failed expectations in it fail the test of the
// parent too. Fork before opening a Device, unless the test is about inheriting it,
// because the child inherits the fd and keeps the connection open.
class Process {
  public:
    explicit Process(std::function<void()> body);
    // Joins if needed.
    ~Process();
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;

    pid_t pid() const {
        return mPid;
    }
    // Waits for it to finish, and fails the test if it failed or crashed.
    void join();
    // SIGKILL, and wait until it's gone.
    void kill();

  private:
    pid_t mPid = -1;
};

#endif
