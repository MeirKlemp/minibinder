// What docs/uapi.md says that the library does with the driver, checked with a
// driver that plays the other process.
#include "ParcelHelpers.h"

#include <minibinder/ProcessState.h>
#include <minibinder/ThreadContext.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>

using namespace minibinder;

namespace {

constexpr std::uint64_t PAYLOAD_AT = 64;

// Records the commands and ioctls. Answers a transaction with the queued events,
// and a reply with an MBR_TRANSACTION_COMPLETE.
class ScriptedDriver : public Driver {
  public:
    // The driver lives as long as the process.
    static ScriptedDriver &install() {
        auto driver = std::make_unique<ScriptedDriver>();
        ScriptedDriver &result = *driver;
        ProcessState::install(std::move(driver));
        return result;
    }

    // An MBR_REPLY or MBR_TRANSACTION with a payload of size zeros.
    static std::vector<std::uint8_t> event(std::uint32_t cmd, std::uint32_t size,
                                           std::uint64_t target = 0) {
        minib_transaction_data td = {};
        td.target.ref = target;
        td.target.type = MINIB_PTR;
        td.buffer = PAYLOAD_AT;
        td.offsets = PAYLOAD_AT + size;
        td.size = size;
        std::vector<std::uint8_t> bytes(sizeof(cmd) + sizeof(td));
        std::memcpy(&bytes[0], &cmd, sizeof(cmd));
        std::memcpy(&bytes[sizeof(cmd)], &td, sizeof(td));
        return bytes;
    }

    void answerTransaction(std::vector<std::uint8_t> reply) {
        std::lock_guard lock(mMutex);
        mReply = std::move(reply);
    }
    void queue(std::vector<std::uint8_t> bytes) {
        std::lock_guard lock(mMutex);
        mQueue.push_back(std::move(bytes));
    }

    std::size_t count(std::uint32_t cmd) {
        std::lock_guard lock(mMutex);
        return std::ranges::count(mCommands, cmd);
    }
    std::size_t frees() {
        std::lock_guard lock(mMutex);
        return std::ranges::count(mFreed, PAYLOAD_AT);
    }
    std::size_t threadExits() {
        std::lock_guard lock(mMutex);
        return mThreadExits;
    }

    int ioctl(unsigned long cmd, void *arg) override {
        if (cmd == MINIB_GET_VERSION) {
            auto *version = static_cast<minib_get_version *>(arg);
            *version = {};
            version->abi_version = MINIB_ABI_VERSION;
        }
        if (cmd == MINIB_GET_EXTENDED_ERROR)
            *static_cast<std::int32_t *>(arg) = 0;
        if (cmd == MINIB_THREAD_EXIT) {
            std::lock_guard lock(mMutex);
            mThreadExits++;
        }
        if (cmd == MINIB_WRITE_READ)
            writeRead(*static_cast<minib_write_read *>(arg));
        return 0;
    }

    const std::uint8_t *mmap(std::size_t size) override {
        mBuffer.resize(size);
        return mBuffer.data();
    }

  private:
    void writeRead(minib_write_read &wr) {
        std::unique_lock lock(mMutex);
        auto *in = reinterpret_cast<const std::uint8_t *>(
            static_cast<std::uintptr_t>(wr.write_buffer));
        while (wr.write_consumed < wr.write_size) {
            std::uint32_t cmd;
            std::memcpy(&cmd, in + wr.write_consumed, sizeof(cmd));
            const std::uint8_t *arg = in + wr.write_consumed + sizeof(cmd);
            wr.write_consumed += sizeof(cmd) + _IOC_SIZE(cmd);
            mCommands.push_back(cmd);
            if (cmd == MBC_FREE_BUFFER) {
                minib_free_buffer buffer;
                std::memcpy(&buffer, arg, sizeof(buffer));
                mFreed.push_back(buffer.buffer);
            }
            if (cmd == MBC_TRANSACTION || cmd == MBC_REPLY) {
                std::uint32_t complete = MBR_TRANSACTION_COMPLETE;
                auto *p = reinterpret_cast<const std::uint8_t *>(&complete);
                mQueue.emplace_back(p, p + sizeof(complete));
            }
            if (cmd == MBC_TRANSACTION)
                mQueue.push_back(mReply);
        }
        wr.read_consumed = 0;
        if (!wr.read_size)
            return;
        if (mQueue.empty()) {
            // An empty read. Don't spin too fast.
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return;
        }
        auto &next = mQueue.front();
        if (next.size() > wr.read_size) {
            ADD_FAILURE() << "the read buffer is too small";
            return;
        }
        std::memcpy(
            reinterpret_cast<void *>(static_cast<std::uintptr_t>(wr.read_buffer)),
            next.data(), next.size());
        wr.read_consumed = next.size();
        mQueue.pop_front();
    }

    std::mutex mMutex;
    std::vector<std::uint8_t> mBuffer;
    std::vector<std::uint8_t> mReply;
    std::deque<std::vector<std::uint8_t>> mQueue;
    std::vector<std::uint32_t> mCommands;
    std::vector<std::uint64_t> mFreed;
    std::size_t mThreadExits = 0;
};

std::unique_ptr<Parcel> callProxy() {
    return Binder::at({ 7, MINIB_HANDLE })
        ->transact(1, std::make_unique<Parcel>(), 0);
}

class CountingBinder : public Binder {
  public:
    std::unique_ptr<Parcel> transact(std::uint32_t, std::unique_ptr<Parcel>,
                                     std::uint32_t) override {
        calls++;
        return std::make_unique<Parcel>();
    }
    std::atomic<int> calls = 0;
};

// Lets a service receive one transaction, until it replied.
void serve(ScriptedDriver &driver, const std::shared_ptr<Binder> &binder,
           std::uint32_t size) {
    driver.queue(ScriptedDriver::event(MBR_TRANSACTION, size, binder->ref().ref));
    std::jthread service([] { ThreadContext::enterThreadPool(); });
    for (int i = 0; i < 3000 && !driver.count(MBC_REPLY); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ProcessState::requestStop();
}

} // namespace

TEST(LibraryContract, CallerGetsTheReply) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::event(MBR_REPLY, 8));
    auto reply = callProxy();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->error(), 0);
    EXPECT_EQ(reply->size(), 8u);
}

TEST(LibraryContract, CallerGetsEINVALForAReplyWithAnUnalignedSize) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::event(MBR_REPLY, 5));
    auto reply = callProxy();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->error(), -EINVAL);
    // The receiver must free every payload.
    reply.reset();
    ThreadContext::flushCommands();
    EXPECT_EQ(driver.frees(), 1u);
}

TEST(LibraryContract, ServiceIsCalled) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<CountingBinder>();
    serve(driver, binder, 8);
    EXPECT_EQ(binder->calls, 1);
    EXPECT_EQ(driver.count(MBC_REPLY), 1u);
    EXPECT_EQ(driver.frees(), 1u);
}

// That the reply carries -EINVAL isn't checked, because the format of an error
// isn't specified.
TEST(LibraryContract, ServiceIsNotCalledForAnUnalignedSize) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<CountingBinder>();
    serve(driver, binder, 5);
    EXPECT_EQ(binder->calls, 0);
    EXPECT_EQ(driver.count(MBC_REPLY), 1u);
    EXPECT_EQ(driver.frees(), 1u);
}

TEST(LibraryContract, ThreadThatUsedTheLibraryExits) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::event(MBR_REPLY, 0));
    std::thread([] { callProxy(); }).join();
    EXPECT_GE(driver.threadExits(), 1u);
}
