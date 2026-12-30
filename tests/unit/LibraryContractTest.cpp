// What docs/uapi.md says that the library does with the driver, checked with a
// driver that plays the other process.
#include "ParcelHelpers.h"
#include "ScriptedDriver.h"

#include <atomic>
#include <thread>

using namespace minibinder;

namespace {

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
    driver.queue(
        ScriptedDriver::delivery(MBR_TRANSACTION, size, binder->ref().ref));
    PoolThread thread;
    EXPECT_TRUE(driver.waitFor(MBC_REPLY));
}

} // namespace

TEST(LibraryContract, CallerGetsTheReply) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::delivery(MBR_REPLY, 8));
    auto reply = callProxy();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->error(), 0);
    EXPECT_EQ(reply->size(), 8u);
}

TEST(LibraryContract, CallerGetsEINVALForAReplyWithAnUnalignedSize) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::delivery(MBR_REPLY, 5));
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

TEST(LibraryContract, ServiceIsNotCalledForAnUnalignedSize) {
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<CountingBinder>();
    serve(driver, binder, 5);
    EXPECT_EQ(binder->calls, 0);
    ASSERT_EQ(driver.count(MBC_REPLY), 1u);
    EXPECT_EQ(driver.frees(), 1u);
    // How the error is encoded is up to the library, so let it decode it.
    auto td = driver.commands(MBC_REPLY)[0].transaction();
    driver.answerTransaction(ScriptedDriver::event(MBR_REPLY, td));
    EXPECT_EQ(callProxy()->error(), -EINVAL);
}

TEST(LibraryContract, ThreadThatUsedTheLibraryExits) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::delivery(MBR_REPLY, 0));
    std::thread([] { callProxy(); }).join();
    EXPECT_GE(driver.threadExits(), 1u);
}
