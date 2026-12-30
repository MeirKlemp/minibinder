#ifndef MINIBINDER_TESTS_SCRIPTED_DRIVER_H_
#define MINIBINDER_TESTS_SCRIPTED_DRIVER_H_

// A driver that plays the other process: it records what the library writes, and
// lets it read what the test queued.
#include <minibinder/Driver.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>
#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>
#include <uapi/minibinder_flags.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

class ScriptedDriver : public minibinder::Driver {
  public:
    using Bytes = std::vector<std::uint8_t>;

    // Where the payload of the events is.
    static constexpr std::uint64_t PAYLOAD_AT = 64;

    // A command that the library wrote.
    struct Command {
        std::uint32_t cmd = 0;
        Bytes arg;
        // Of a transaction or reply.
        Bytes data;
        std::vector<std::uint32_t> offsets;

        template <class T> T as() const {
            T value = {};
            EXPECT_EQ(arg.size(), sizeof(value));
            std::memcpy(&value, arg.data(), std::min(arg.size(), sizeof(value)));
            return value;
        }
        minib_transaction_data transaction() const {
            return as<minib_transaction_data>();
        }
        minib_object_ref object() const {
            return as<minib_object_ref>();
        }
    };

    // The driver lives as long as the process.
    static ScriptedDriver &install() {
        auto driver = std::make_unique<ScriptedDriver>();
        ScriptedDriver &result = *driver;
        minibinder::ProcessState::install(std::move(driver));
        return result;
    }

    // Commands for the library to read.
    static Bytes event(std::uint32_t cmd) {
        Bytes bytes(sizeof(cmd));
        std::memcpy(&bytes[0], &cmd, sizeof(cmd));
        return bytes;
    }
    template <class T> static Bytes event(std::uint32_t cmd, const T &arg) {
        Bytes bytes = event(cmd);
        auto *p = reinterpret_cast<const std::uint8_t *>(&arg);
        bytes.insert(bytes.end(), p, p + sizeof(arg));
        return bytes;
    }
    // An MBR_REPLY or MBR_TRANSACTION with a payload of this size, which setPayload
    // fills in.
    static Bytes delivery(std::uint32_t cmd, std::uint32_t size,
                          std::uint64_t target = 0) {
        minib_transaction_data td = {};
        td.target.ref = target;
        td.target.type = MINIB_PTR;
        td.buffer = PAYLOAD_AT;
        td.offsets = PAYLOAD_AT + size;
        td.size = size;
        return event(cmd, td);
    }

    // Puts a payload in the buffer. Returns the event that delivers it.
    Bytes setPayload(std::uint32_t cmd, const Bytes &data,
                     const std::vector<std::uint32_t> &offsets = {}) {
        std::lock_guard lock(mMutex);
        if (!data.empty())
            std::memcpy(&mBuffer[PAYLOAD_AT], data.data(), data.size());
        if (!offsets.empty())
            std::memcpy(&mBuffer[PAYLOAD_AT + data.size()], offsets.data(),
                        offsets.size() * sizeof(offsets[0]));
        minib_transaction_data td = {};
        td.buffer = PAYLOAD_AT;
        td.offsets = PAYLOAD_AT + data.size();
        td.size = data.size();
        td.nr_offsets = offsets.size();
        return event(cmd, td);
    }

    // What to read after each transaction from now on, after its
    // MBR_TRANSACTION_COMPLETE.
    void answerTransaction(Bytes reply) {
        answerTransaction(std::vector<Bytes>{ std::move(reply) });
    }
    void answerTransaction(std::vector<Bytes> events) {
        std::lock_guard lock(mMutex);
        mAnswer = std::move(events);
    }
    void queue(Bytes bytes) {
        std::lock_guard lock(mMutex);
        mQueue.push_back(std::move(bytes));
    }
    // Refuses the next command like this one, with a positive errno.
    void refuse(std::uint32_t cmd, int error) {
        std::lock_guard lock(mMutex);
        mRefused = { cmd, error };
    }
    // Replaces the result of an ioctl that isn't MINIB_WRITE_READ.
    void onIoctl(std::function<std::optional<int>(unsigned long, void *)> hook) {
        std::lock_guard lock(mMutex);
        mHook = std::move(hook);
    }

    // What the library wrote.
    std::vector<Command> commands(std::uint32_t cmd) {
        std::lock_guard lock(mMutex);
        std::vector<Command> result;
        std::ranges::copy_if(mCommands, std::back_inserter(result),
                             [&](const Command &c) { return c.cmd == cmd; });
        return result;
    }
    std::size_t count(std::uint32_t cmd) {
        return commands(cmd).size();
    }
    // Waits until it wrote cmd this many times.
    bool waitFor(std::uint32_t cmd, std::size_t times = 1) {
        for (int i = 0; i < 3000 && count(cmd) < times; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return count(cmd) >= times;
    }
    std::size_t frees() {
        std::size_t result = 0;
        for (const Command &command : commands(MBC_FREE_BUFFER))
            result += command.as<minib_free_buffer>().buffer == PAYLOAD_AT;
        return result;
    }
    std::size_t threadExits() {
        std::lock_guard lock(mMutex);
        return mThreadExits;
    }

    int ioctl(unsigned long cmd, void *arg) override {
        if (cmd == MINIB_WRITE_READ)
            return writeRead(*static_cast<minib_write_read *>(arg));
        std::lock_guard lock(mMutex);
        if (cmd == MINIB_GET_VERSION) {
            auto *version = static_cast<minib_get_version *>(arg);
            *version = {};
            version->abi_version = MINIB_ABI_VERSION;
        }
        if (cmd == MINIB_GET_EXTENDED_ERROR)
            *static_cast<std::int32_t *>(arg) = 0;
        if (cmd == MINIB_THREAD_EXIT)
            mThreadExits++;
        if (mHook)
            return mHook(cmd, arg).value_or(0);
        return 0;
    }

    const std::uint8_t *mmap(std::size_t size) override {
        mBuffer.resize(size);
        return mBuffer.data();
    }

  private:
    static const std::uint8_t *pointer(std::uint64_t address) {
        return reinterpret_cast<const std::uint8_t *>(
            static_cast<std::uintptr_t>(address));
    }

    void record(std::uint32_t cmd, const std::uint8_t *arg) {
        Command command{ cmd, { arg, arg + _IOC_SIZE(cmd) }, {}, {} };
        if (cmd == MBC_TRANSACTION || cmd == MBC_REPLY) {
            auto td = command.transaction();
            if (td.size)
                command.data.assign(pointer(td.buffer),
                                    pointer(td.buffer) + td.size);
            command.offsets.resize(td.nr_offsets);
            if (td.nr_offsets)
                std::memcpy(command.offsets.data(), pointer(td.offsets),
                            td.nr_offsets * sizeof(std::uint32_t));
        }
        mCommands.push_back(std::move(command));
    }

    int writeRead(minib_write_read &wr) {
        std::unique_lock lock(mMutex);
        if (wr.write_size > MINIB_MAX_WRITE_READ_SIZE ||
            wr.read_size > MINIB_MAX_WRITE_READ_SIZE) {
            ADD_FAILURE() << "the driver would refuse the size";
            return -EINVAL;
        }
        const std::uint8_t *in = pointer(wr.write_buffer);
        while (wr.write_consumed < wr.write_size) {
            std::uint32_t cmd;
            std::memcpy(&cmd, in + wr.write_consumed, sizeof(cmd));
            if (mRefused && mRefused->first == cmd)
                return -std::exchange(mRefused, std::nullopt)->second;
            record(cmd, in + wr.write_consumed + sizeof(cmd));
            wr.write_consumed += sizeof(cmd) + _IOC_SIZE(cmd);
            if (cmd == MBC_TRANSACTION)
                mQueue.insert(mQueue.begin(), mAnswer.begin(), mAnswer.end());
            // It's read before what another process answers.
            if (cmd == MBC_TRANSACTION || cmd == MBC_REPLY)
                mQueue.push_front(event(MBR_TRANSACTION_COMPLETE));
        }
        wr.read_consumed = 0;
        if (!wr.read_size)
            return 0;
        if (mQueue.empty()) {
            // An empty read. Don't spin too fast.
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return 0;
        }
        const Bytes &next = mQueue.front();
        if (next.size() > wr.read_size) {
            ADD_FAILURE() << "the read buffer is too small";
            return -ENOSPC;
        }
        std::memcpy(const_cast<std::uint8_t *>(pointer(wr.read_buffer)),
                    next.data(), next.size());
        wr.read_consumed = next.size();
        mQueue.pop_front();
        return 0;
    }

    std::mutex mMutex;
    Bytes mBuffer;
    std::vector<Bytes> mAnswer;
    std::deque<Bytes> mQueue;
    std::optional<std::pair<std::uint32_t, int>> mRefused;
    std::function<std::optional<int>(unsigned long, void *)> mHook;
    std::vector<Command> mCommands;
    std::size_t mThreadExits = 0;
};

// A thread in the pool, until the end of the scope. The pool can't be started
// again.
class PoolThread {
  public:
    PoolThread() : mThread([] { minibinder::ThreadContext::enterThreadPool(); }) {
    }
    ~PoolThread() {
        minibinder::ProcessState::requestStop();
    }

  private:
    std::jthread mThread;
};

#endif
