#ifndef MINIBINDER_TESTS_FIXTURES_H_
#define MINIBINDER_TESTS_FIXTURES_H_

// What most of the driver tests share: other processes to talk to, and shortcuts
// for the usual sequences of commands.
//
// The shortcuts check what they do. When something unexpected happens they fail the
// test and throw Aborted, because whatever comes next would only time out.

#include "Helpers.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <semaphore>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/mman.h>
#include <unistd.h>

using Location = std::source_location;

// The object of the context manager, and another object of whoever needs one.
inline constexpr std::uint64_t MANAGER = 0x1000;
inline constexpr std::uint64_t OBJECT = 0x2000;

inline constexpr int QUIET_MS = 150;
inline constexpr std::uint32_t TRANSACTION_SIZE =
    sizeof(std::uint32_t) + sizeof(minib_transaction_data);
inline constexpr std::uint32_t OBJECT_SIZE =
    sizeof(std::uint32_t) + sizeof(minib_object_ref);

struct Aborted : std::runtime_error {
    Aborted() : std::runtime_error("stopped after the failure above") {
    }
};

// For the body of a process or thread. The failure was already recorded.
inline std::function<void()> guarded(std::function<void()> body) {
    return [body = std::move(body)] {
        try {
            body();
        } catch (const Aborted &) {
        }
    };
}

class Thread {
  public:
    explicit Thread(std::function<void()> body)
        : mThread(guarded(std::move(body))) {
    }
    void join() {
        mThread.join();
    }

  private:
    std::jthread mThread;
};

// Between threads. Channel is only for processes.
class Signal {
  public:
    void send() {
        mSemaphore.release();
    }
    void wait() {
        if (mSemaphore.try_acquire_for(
                std::chrono::milliseconds(DEFAULT_TIMEOUT_MS)))
            return;
        ADD_FAILURE() << "the other thread didn't signal";
        throw Aborted();
    }

  private:
    std::counting_semaphore<> mSemaphore{ 0 };
};

// Waits until the thread sleeps. The thread sets tid right before it blocks.
inline void waitUntilAsleep(const std::atomic<pid_t> &tid) {
    for (int i = 0; i < DEFAULT_TIMEOUT_MS; i++) {
        if (tid) {
            std::string path =
                "/proc/self/task/" + std::to_string(tid.load()) + "/stat";
            char state = 0;
            if (std::FILE *file = std::fopen(path.c_str(), "r")) {
                if (std::fscanf(file, "%*d (%*[^)]) %c", &state) != 1)
                    state = 0;
                std::fclose(file);
            }
            if (state == 'S')
                return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ADD_FAILURE() << "the thread doesn't block";
    throw Aborted();
}

// A readable page followed by one that isn't.
class GuardedPage {
  public:
    GuardedPage() : mSize(sysconf(_SC_PAGESIZE)) {
        void *base = mmap(nullptr, 2 * mSize, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED ||
            mprotect(static_cast<char *>(base) + mSize, mSize, PROT_NONE))
            throw std::runtime_error("GuardedPage");
        mBase = static_cast<std::uint8_t *>(base);
    }
    ~GuardedPage() {
        munmap(mBase, 2 * mSize);
    }
    GuardedPage(const GuardedPage &) = delete;
    GuardedPage &operator=(const GuardedPage &) = delete;

    // The first address that can't be read.
    std::uint8_t *end() const {
        return mBase + mSize;
    }

  private:
    std::size_t mSize;
    std::uint8_t *mBase;
};

inline std::uint64_t address(const void *pointer) {
    return reinterpret_cast<std::uintptr_t>(pointer);
}

// A payload of size bytes that is different for each seed.
inline std::vector<std::uint8_t> pattern(std::size_t size, unsigned seed = 1) {
    std::vector<std::uint8_t> data(size);
    for (std::size_t i = 0; i < size; i++)
        data[i] = static_cast<std::uint8_t>(i * 7 + i / 251 + seed);
    return data;
}

// A payload of objects, one after the other.
struct Payload {
    Payload(std::initializer_list<minib_object_ref> objects) {
        for (const auto &object : objects)
            add(object);
    }
    void add(const minib_object_ref &object) {
        offsets.push_back(data.size());
        auto *p = reinterpret_cast<const std::uint8_t *>(&object);
        data.insert(data.end(), p, p + sizeof(object));
    }

    std::vector<std::uint8_t> data;
    std::vector<std::uint32_t> offsets;
};

// The payload must outlive the write.
inline minib_transaction_data carrying(minib_object_ref target, std::uint32_t code,
                                       const Payload &payload) {
    return transaction(target, code, payload.data, payload.offsets);
}
minib_transaction_data carrying(minib_object_ref, std::uint32_t,
                                Payload &&) = delete;

inline void expectObject(const minib_object_ref &actual,
                         const minib_object_ref &expected,
                         Location where = Location::current()) {
    testing::ScopedTrace trace(where.file_name(), where.line(), "expectObject");
    EXPECT_EQ(actual.ref, expected.ref);
    EXPECT_EQ(actual.type, expected.type);
}

// The next event of the calling thread, which must be cmd.
inline Event expectNext(const Device &device, std::uint32_t cmd,
                        Location where = Location::current()) {
    testing::ScopedTrace trace(where.file_name(), where.line(), "expectNext");
    auto event = device.next();
    if (event && event->cmd == cmd)
        return *event;
    ADD_FAILURE() << "expected " << eventName(cmd) << " but read "
                  << (event ? eventName(event->cmd) : "nothing");
    throw Aborted();
}

// The next event, which must be cmd for that object of the process.
inline void expectNext(const Device &device, std::uint32_t cmd,
                       std::uint64_t object, Location where = Location::current()) {
    expectObject(expectNext(device, cmd, where).object, ptr(object), where);
}

inline void expectNothing(const Device &device, int timeoutMs = QUIET_MS,
                          Location where = Location::current()) {
    testing::ScopedTrace trace(where.file_name(), where.line(), "expectNothing");
    auto event = device.next(timeoutMs);
    EXPECT_FALSE(event) << "read " << eventName(event->cmd);
}

// The next event is MBR_FAILED_REPLY or MBR_DEAD_REPLY for this (positive) errno.
inline void expectError(const Device &device, std::uint32_t cmd, int error,
                        Location where = Location::current()) {
    expectNext(device, cmd, where);
    testing::ScopedTrace trace(where.file_name(), where.line(), "expectError");
    EXPECT_EQ(device.extendedError(), -error);
}

// The next events in any order, for when the order isn't specified. Returns them in
// the order of cmds.
inline std::vector<Event> expectInAnyOrder(const Device &device,
                                           const std::vector<std::uint32_t> &cmds,
                                           Location where = Location::current()) {
    testing::ScopedTrace trace(where.file_name(), where.line(), "expectInAnyOrder");
    std::vector<Event> found(cmds.size());
    std::vector<bool> done(cmds.size());
    for (std::size_t n = 0; n < cmds.size(); n++) {
        auto event = device.next();
        std::size_t i = 0;
        while (event && i < cmds.size() && (done[i] || cmds[i] != event->cmd))
            i++;
        if (!event || i == cmds.size()) {
            ADD_FAILURE() << "unexpectedly read "
                          << (event ? eventName(event->cmd) : "nothing");
            throw Aborted();
        }
        done[i] = true;
        found[i] = *event;
    }
    return found;
}

// Writes all the commands successfully.
inline void write(const Device &device, const Commands &commands,
                  Location where = Location::current()) {
    testing::ScopedTrace trace(where.file_name(), where.line(), "write");
    IoResult result = device.write(commands);
    EXPECT_EQ(result.error, 0) << std::strerror(result.error);
    EXPECT_EQ(result.writeConsumed, commands.bytes.size());
    if (result.error || result.writeConsumed != commands.bytes.size())
        throw Aborted();
}

inline void write(const Device &device, std::uint32_t cmd,
                  Location where = Location::current()) {
    write(device, Commands().add(cmd), where);
}

inline void write(const Device &device, std::uint32_t cmd,
                  const minib_object_ref &object,
                  Location where = Location::current()) {
    write(device, Commands().add(cmd, object), where);
}

inline void freeBuffer(const Device &device, std::uint64_t buffer,
                       Location where = Location::current()) {
    write(device,
          Commands().add(MBC_FREE_BUFFER, minib_free_buffer{ .buffer = buffer }),
          where);
}

inline void freeBuffer(const Device &device, const Event &event,
                       Location where = Location::current()) {
    freeBuffer(device, event.transaction.buffer, where);
}

// Sends a transaction, without waiting for the reply.
inline void call(const Device &device, const minib_transaction_data &td,
                 Location where = Location::current()) {
    write(device, Commands().add(MBC_TRANSACTION, td), where);
    expectNext(device, MBR_TRANSACTION_COMPLETE, where);
}

// Sends a transaction that can't be sent.
inline void callFails(const Device &device, const minib_transaction_data &td,
                      std::uint32_t cmd, int error,
                      Location where = Location::current()) {
    write(device, Commands().add(MBC_TRANSACTION, td), where);
    expectError(device, cmd, error, where);
}

inline void reply(const Device &device, const minib_transaction_data &td = {},
                  Location where = Location::current()) {
    write(device, Commands().add(MBC_REPLY, td), where);
    expectNext(device, MBR_TRANSACTION_COMPLETE, where);
}

// Calls a target that replies, and returns the MBR_REPLY.
inline Event callAndWait(const Device &device, const minib_transaction_data &td,
                         Location where = Location::current()) {
    call(device, td, where);
    return expectNext(device, MBR_REPLY, where);
}

// Sends an object of the process that nobody used yet, in a transaction or a reply.
inline void sendObject(const Device &device, std::uint32_t cmd,
                       minib_object_ref target, std::uint64_t object = OBJECT,
                       Location where = Location::current()) {
    Payload payload({ ptr(object) });
    write(device, Commands().add(cmd, carrying(target, 0, payload)), where);
    expectNext(device, MBR_ACQUIRE, object, where);
    expectNext(device, MBR_TRANSACTION_COMPLETE, where);
    write(device, MBC_ACQUIRE_DONE, ptr(object), where);
}

inline void replyObject(const Device &device, std::uint64_t object = OBJECT,
                        Location where = Location::current()) {
    sendObject(device, MBC_REPLY, {}, object, where);
}

// The object in a received payload.
inline minib_object_ref objectAt(const Device &device, const Event &event,
                                 std::size_t index = 0,
                                 Location where = Location::current()) {
    const auto &td = event.transaction;
    auto payload = device.payload(td);
    std::uint32_t offset = 0;
    if (index < td.nr_offsets)
        std::memcpy(&offset, device.at(td.offsets) + index * sizeof(offset),
                    sizeof(offset));
    if (index >= td.nr_offsets ||
        offset + sizeof(minib_object_ref) > payload.size()) {
        testing::ScopedTrace trace(where.file_name(), where.line(), "objectAt");
        ADD_FAILURE() << "no object " << index << " in the payload";
        throw Aborted();
    }
    minib_object_ref object;
    std::memcpy(&object, &payload[offset], sizeof(object));
    return object;
}

inline int setContextManager(const Device &device, minib_object_ref object) {
    minib_set_ctx_manager manager = { .object = object };
    return device.ioctl(MINIB_SET_CTX_MANAGER, &manager);
}

// Makes MANAGER the context manager, and the calling thread a looper.
inline void becomeManager(const Device &device,
                          Location where = Location::current()) {
    testing::ScopedTrace trace(where.file_name(), where.line(), "becomeManager");
    int error = setContextManager(device, ptr(MANAGER));
    EXPECT_EQ(error, 0) << std::strerror(error);
    if (error)
        throw Aborted();
    write(device, MBC_ENTER_LOOPER);
    expectNext(device, MBR_ACQUIRE, MANAGER);
    write(device, MBC_ACQUIRE_DONE, ptr(MANAGER));
}

// Another process with its own Device. After body returns it stays alive, without
// reading anything, until stop() or the end of the test. Create all of them before
// the Device of the test.
class Peer {
  public:
    // The channel is connected to send() and receive().
    using Body = std::function<void(Device &, Channel &)>;

    explicit Peer(Body body, std::size_t mapSize = MAX_MAP_SIZE)
        : Peer(std::move(body), mapSize, false) {
    }
    ~Peer() {
        stop();
    }

    void send(std::uint64_t value = 0) {
        mChannel.send(value);
    }
    std::uint64_t receive() {
        return mChannel.receive();
    }

    // Lets it exit normally, and waits for it.
    void stop() {
        if (!mStopped)
            mControl.send();
        mStopped = true;
        mProcess.join();
    }
    void kill() {
        mStopped = true;
        mProcess.kill();
    }

  protected:
    Peer(Body body, std::size_t mapSize, bool manager)
        : mProcess(guarded([this, body = std::move(body), mapSize, manager] {
              Device device(mapSize);
              if (manager)
                  becomeManager(device);
              mControl.send();
              body(device, mChannel);
              mControl.receive(15000);
          })) {
        mControl.receive();
    }

  private:
    Channel mChannel;
    Channel mControl;
    bool mStopped = false;
    Process mProcess;
};

// A Peer that is the context manager. Its main thread is a looper.
class Manager : public Peer {
  public:
    explicit Manager(Body body, std::size_t mapSize = MAX_MAP_SIZE)
        : Peer(std::move(body), mapSize, true) {
    }
};

// Sends an object of this process to a context manager that calls takeObject().
inline void giveObject(const Device &device, std::uint64_t object = OBJECT,
                       Location where = Location::current()) {
    sendObject(device, MBC_TRANSACTION, handle(0), object, where);
    expectNext(device, MBR_REPLY, where);
}

// Receives a transaction with an object, keeps the object and replies.
inline minib_object_ref takeObject(const Device &device,
                                   Location where = Location::current()) {
    Event event = expectNext(device, MBR_TRANSACTION, where);
    minib_object_ref object = objectAt(device, event, 0, where);
    write(device, MBC_ACQUIRE, object, where);
    freeBuffer(device, event, where);
    reply(device, {}, where);
    return object;
}

// The body of a Manager that takes an object from one process, and then gives it to
// the next one, which calls lookUp().
inline void registry(Device &device, Channel &) {
    Payload payload({ takeObject(device) });
    expectNext(device, MBR_TRANSACTION);
    reply(device, carrying({}, 0, payload));
}

// Asks the context manager for an object. The reply isn't freed and keeps the
// handle.
inline minib_object_ref lookUp(const Device &device,
                               Location where = Location::current()) {
    Event event = callAndWait(device, transaction(handle(0), 0), where);
    return objectAt(device, event, 0, where);
}

// One read that isn't empty, or its error. Don't mix with next().
inline IoResult readSome(const Device &device,
                         std::uint32_t size = MINIB_MAX_WRITE_READ_SIZE) {
    IoResult result;
    do {
        result = device.read(size);
    } while (!result.error && result.events.empty());
    return result;
}

#endif
