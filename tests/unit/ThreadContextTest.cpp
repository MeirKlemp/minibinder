// How the library talks with the driver, on both sides of a call.
#include "ParcelHelpers.h"
#include "ScriptedDriver.h"

#include <minibinder/ThreadContext.h>

#include <functional>
#include <stdexcept>
#include <thread>

using namespace minibinder;

namespace {

using Command = ScriptedDriver::Command;

std::unique_ptr<Parcel> call(std::uint32_t code = 1,
                             std::unique_ptr<Parcel> data = nullptr,
                             std::uint32_t flags = 0) {
    if (!data)
        data = std::make_unique<Parcel>();
    auto reply =
        Binder::at({ 7, MINIB_HANDLE })->transact(code, std::move(data), flags);
    EXPECT_TRUE(reply);
    return reply ? std::move(reply) : std::make_unique<Parcel>();
}

class FunctionBinder : public Binder {
  public:
    using Function = std::function<std::unique_ptr<Parcel>(
        std::uint32_t code, std::unique_ptr<Parcel> data, std::uint32_t flags)>;

    explicit FunctionBinder(Function function) : mFunction(std::move(function)) {
    }
    std::unique_ptr<Parcel> transact(std::uint32_t code,
                                     std::unique_ptr<Parcel> data,
                                     std::uint32_t flags) override {
        return mFunction(code, std::move(data), flags);
    }

  private:
    Function mFunction;
};

minib_transaction_data to(const std::shared_ptr<Binder> &binder) {
    minib_transaction_data td = {};
    td.target.ref = binder->ref().ref;
    td.target.type = binder->ref().type;
    return td;
}

minib_object_ref object(const std::shared_ptr<Binder> &binder) {
    return to(binder).target;
}

// Delivers a transaction to the binder in a thread of the pool, and returns the
// MBC_REPLY.
Command serve(ScriptedDriver &driver, const std::shared_ptr<Binder> &binder,
              minib_transaction_data td = {}) {
    td.target = object(binder);
    driver.queue(ScriptedDriver::event(MBR_TRANSACTION, td));
    PoolThread thread;
    EXPECT_TRUE(driver.waitFor(MBC_REPLY));
    auto replies = driver.commands(MBC_REPLY);
    EXPECT_EQ(replies.size(), 1u);
    return replies.empty() ? Command() : replies[0];
}

// What the caller gets from this reply, if it has no payload.
std::unique_ptr<Parcel> decode(ScriptedDriver &driver, const Command &reply) {
    auto td = reply.transaction();
    EXPECT_EQ(td.size, 0u);
    driver.answerTransaction(ScriptedDriver::event(MBR_REPLY, td));
    return call();
}

} // namespace

TEST(Transact, SendsTheParcel) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(
        ScriptedDriver::event(MBR_REPLY, minib_transaction_data()));
    auto data = std::make_unique<Parcel>();
    data->writeInt32(5);
    data->writeBinder(Binder::at({ 9, MINIB_HANDLE }));
    auto bytes = bytesOf(*data);
    auto offsets = offsetsOf(*data);
    auto reply = call(3, std::move(data), 0x10);
    EXPECT_EQ(reply->error(), 0);
    EXPECT_EQ(reply->size(), 0u);

    auto sent = driver.commands(MBC_TRANSACTION);
    ASSERT_EQ(sent.size(), 1u);
    auto td = sent[0].transaction();
    EXPECT_EQ(td.target.ref, 7u);
    EXPECT_EQ(td.target.type, static_cast<__u32>(MINIB_HANDLE));
    EXPECT_EQ(td.code, 3u);
    EXPECT_EQ(td.flags, 0x10u);
    EXPECT_EQ(sent[0].data, bytes);
    EXPECT_EQ(sent[0].offsets, offsets);
}

TEST(Transact, ReturnsTheReplyAndFreesItOnce) {
    auto &driver = ScriptedDriver::install();
    Parcel content;
    content.writeString("hello");
    content.writeInt32(6);
    driver.answerTransaction(driver.setPayload(MBR_REPLY, bytesOf(content)));
    auto reply = call();
    EXPECT_EQ(reply->error(), 0);
    EXPECT_EQ(reply->readString(), "hello");
    EXPECT_EQ(reply->readInt32(), 6);
    ThreadContext::flushCommands();
    EXPECT_EQ(driver.frees(), 0u);
    reply.reset();
    ThreadContext::flushCommands();
    EXPECT_EQ(driver.frees(), 1u);
}

TEST(Transact, ErrorHasTheReasonOfTheDriver) {
    for (std::uint32_t cmd : { MBR_FAILED_REPLY, MBR_DEAD_REPLY }) {
        // Each driver is for a whole process.
        static ScriptedDriver &driver = ScriptedDriver::install();
        driver.onIoctl([](unsigned long request, void *arg) {
            if (request == MINIB_GET_EXTENDED_ERROR)
                *static_cast<std::int32_t *>(arg) = -ENOSPC;
            return 0;
        });
        driver.answerTransaction(ScriptedDriver::event(cmd));
        EXPECT_EQ(call()->error(), -ENOSPC);
    }
}

TEST(Transact, ErrorWithoutAReason) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::event(MBR_FAILED_REPLY));
    EXPECT_EQ(call()->error(), -EIO);
    driver.answerTransaction(ScriptedDriver::event(MBR_DEAD_REPLY));
    EXPECT_EQ(call()->error(), -ESRCH);
    // The next call isn't affected.
    driver.answerTransaction(
        ScriptedDriver::event(MBR_REPLY, minib_transaction_data()));
    EXPECT_EQ(call()->error(), 0);
}

// A command that the driver refuses must not be written again with the next one.
TEST(Transact, RefusedCommandIsDropped) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(
        ScriptedDriver::event(MBR_REPLY, minib_transaction_data()));
    driver.refuse(MBC_TRANSACTION, EFAULT);
    EXPECT_EQ(call(1)->error(), -EFAULT);
    EXPECT_EQ(call(2)->error(), 0);
    auto sent = driver.commands(MBC_TRANSACTION);
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].transaction().code, 2u);
}

// The other process calls back before it replies.
TEST(Transact, HandlesACallbackWhileItWaits) {
    auto &driver = ScriptedDriver::install();
    auto caller = std::this_thread::get_id();
    std::uint32_t received = 0;
    auto binder =
        Binder::create<FunctionBinder>([&](std::uint32_t code, auto, auto) {
            EXPECT_EQ(std::this_thread::get_id(), caller);
            received = code;
            return std::make_unique<Parcel>();
        });
    auto callback = to(binder);
    callback.code = 5;
    minib_transaction_data reply = {};
    driver.answerTransaction({ ScriptedDriver::event(MBR_TRANSACTION, callback),
                               ScriptedDriver::event(MBR_REPLY, reply) });
    EXPECT_EQ(call()->error(), 0);
    EXPECT_EQ(received, 5u);
    EXPECT_EQ(driver.count(MBC_REPLY), 1u);
}

// And the callback calls the other process again.
TEST(Transact, CallbackCanCall) {
    auto &driver = ScriptedDriver::install();
    minib_transaction_data empty = {};
    auto binder = Binder::create<FunctionBinder>([&](auto...) {
        driver.answerTransaction(ScriptedDriver::event(MBR_FAILED_REPLY));
        EXPECT_EQ(call(2)->error(), -EIO);
        return std::make_unique<Parcel>();
    });
    driver.answerTransaction({ ScriptedDriver::event(MBR_TRANSACTION, to(binder)),
                               ScriptedDriver::event(MBR_REPLY, empty) });
    EXPECT_EQ(call(1)->error(), 0);
    EXPECT_EQ(driver.count(MBC_TRANSACTION), 2u);
    EXPECT_EQ(driver.count(MBC_REPLY), 1u);
}

TEST(Service, GetsTheTransaction) {
    auto &driver = ScriptedDriver::install();
    Parcel content;
    content.writeString("hello");
    auto delivered = driver.setPayload(MBR_TRANSACTION, bytesOf(content));
    minib_transaction_data td;
    std::memcpy(&td, &delivered[sizeof(std::uint32_t)], sizeof(td));
    td.code = 5;
    td.flags = 0x20;
    auto binder = Binder::create<FunctionBinder>(
        [](std::uint32_t code, std::unique_ptr<Parcel> data, std::uint32_t flags) {
            EXPECT_EQ(code, 5u);
            EXPECT_EQ(flags, 0x20u);
            EXPECT_EQ(data->readString(), "hello");
            return std::make_unique<Parcel>();
        });
    serve(driver, binder, td);
    EXPECT_EQ(driver.frees(), 1u);
}

TEST(Service, SendsItsReply) {
    auto &driver = ScriptedDriver::install();
    Parcel expected;
    expected.writeInt32(5);
    expected.writeBinder(Binder::at({ 9, MINIB_HANDLE }));
    auto binder = Binder::create<FunctionBinder>(
        [&](auto...) { return std::make_unique<Parcel>(expected); });
    Command reply = serve(driver, binder);
    EXPECT_EQ(reply.data, bytesOf(expected));
    EXPECT_EQ(reply.offsets, offsetsOf(expected));
}

TEST(Service, ErrorReachesTheCaller) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<FunctionBinder>([](auto...) {
        auto reply = std::make_unique<Parcel>();
        reply->writeInt32(5);
        reply->setError(-EPERM);
        return reply;
    });
    EXPECT_EQ(decode(driver, serve(driver, binder))->error(), -EPERM);
}

TEST(Service, WithoutAReplySendsAnEmptyOne) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<FunctionBinder>([](auto...) { return nullptr; });
    EXPECT_EQ(decode(driver, serve(driver, binder))->error(), 0);
}

TEST(Service, ExceptionBecomesAnError) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<FunctionBinder>(
        [](auto...) -> std::unique_ptr<Parcel> { throw std::runtime_error("no"); });
    EXPECT_EQ(decode(driver, serve(driver, binder))->error(), -EIO);
}

TEST(Service, KnowsItsCaller) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<FunctionBinder>([](auto...) {
        EXPECT_EQ(ThreadContext::callingPid(), 4321);
        EXPECT_EQ(ThreadContext::callingUid(), 1234u);
        return std::make_unique<Parcel>();
    });
    auto td = to(binder);
    td.sender_pid = 4321;
    td.sender_euid = 1234;
    // In a callback, so that this thread can check it before and after.
    driver.answerTransaction(
        { ScriptedDriver::event(MBR_TRANSACTION, td),
          ScriptedDriver::event(MBR_REPLY, minib_transaction_data()) });
    EXPECT_EQ(ThreadContext::callingPid(), getpid());
    EXPECT_EQ(ThreadContext::callingUid(), getuid());
    call();
    EXPECT_EQ(driver.count(MBC_REPLY), 1u);
    EXPECT_EQ(ThreadContext::callingPid(), getpid());
    EXPECT_EQ(ThreadContext::callingUid(), getuid());
}

// More than fits in one ioctl. The driver of the test fails if any is too big.
TEST(Service, CanWriteManyCommands) {
    auto &driver = ScriptedDriver::install();
    std::vector<std::shared_ptr<Binder>> proxies;
    auto binder = Binder::create<FunctionBinder>([&](auto...) {
        for (std::uint64_t number = 100; number < 300; number++)
            proxies.push_back(Binder::at({ number, MINIB_HANDLE }));
        return std::make_unique<Parcel>();
    });
    serve(driver, binder);
    auto acquires = driver.commands(MBC_ACQUIRE);
    ASSERT_EQ(acquires.size(), 200u);
    for (std::size_t i = 0; i < acquires.size(); i++)
        EXPECT_EQ(acquires[i].object().ref, 100 + i);
}

TEST(References, ProxyAcquiresItsHandle) {
    auto &driver = ScriptedDriver::install();
    auto proxy = Binder::at({ 7, MINIB_HANDLE });
    EXPECT_EQ(Binder::at({ 7, MINIB_HANDLE }), proxy);
    auto acquires = driver.commands(MBC_ACQUIRE);
    ASSERT_EQ(acquires.size(), 1u);
    EXPECT_EQ(acquires[0].object().ref, 7u);
    EXPECT_EQ(acquires[0].object().type, static_cast<__u32>(MINIB_HANDLE));
    EXPECT_EQ(driver.count(MBC_RELEASE), 0u);
    proxy.reset();
    auto releases = driver.commands(MBC_RELEASE);
    ASSERT_EQ(releases.size(), 1u);
    EXPECT_EQ(releases[0].object().ref, 7u);
}

// Other processes use the binder between the MBR_ACQUIRE and the MBR_RELEASE.
TEST(References, AcquiredBinderStaysAlive) {
    auto &driver = ScriptedDriver::install();
    auto binder = newBinder();
    std::weak_ptr<Binder> weak = binder;
    auto ref = object(binder);
    PoolThread thread;
    driver.queue(ScriptedDriver::event(MBR_ACQUIRE, ref));
    ASSERT_TRUE(driver.waitFor(MBC_ACQUIRE_DONE));
    auto done = driver.commands(MBC_ACQUIRE_DONE);
    EXPECT_EQ(done[0].object().ref, ref.ref);
    EXPECT_EQ(done[0].object().type, ref.type);
    binder.reset();
    EXPECT_FALSE(weak.expired());

    driver.queue(ScriptedDriver::event(MBR_RELEASE, ref));
    for (int i = 0; i < 3000 && !weak.expired(); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_TRUE(weak.expired());
}

TEST(References, ReleasedBinderStaysWithItsOwner) {
    auto &driver = ScriptedDriver::install();
    auto binder = newBinder();
    auto ref = object(binder);
    PoolThread thread;
    for (std::size_t i = 1; i <= 2; i++) {
        driver.queue(ScriptedDriver::event(MBR_ACQUIRE, ref));
        ASSERT_TRUE(driver.waitFor(MBC_ACQUIRE_DONE, i));
        driver.queue(ScriptedDriver::event(MBR_RELEASE, ref));
    }
    EXPECT_EQ(Binder::at({ ref.ref, MINIB_PTR }), binder);
}

TEST(ContextManagerRequest, IsForTheDriver) {
    auto &driver = ScriptedDriver::install();
    auto binder = newBinder();
    int result = 0;
    driver.onIoctl([&](unsigned long request, void *arg) {
        EXPECT_EQ(request, static_cast<unsigned long>(MINIB_SET_CTX_MANAGER));
        EXPECT_EQ(static_cast<minib_set_ctx_manager *>(arg)->object.ref,
                  binder->ref().ref);
        return result;
    });
    EXPECT_EQ(ThreadContext::setContextManager(binder->ref()), 0);
    result = -EBUSY;
    EXPECT_NE(ThreadContext::setContextManager(binder->ref()), 0);
    driver.onIoctl(nullptr);
}
