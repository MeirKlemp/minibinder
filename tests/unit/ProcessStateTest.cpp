// The connection of the process, its thread pool, and the driver that it uses.
#include "ParcelHelpers.h"
#include "ScriptedDriver.h"

#include <minibinder/ContextManager.h>
#include <minibinder/Services.h>

#include <stdexcept>
#include <system_error>

using namespace minibinder;

namespace {

// A driver with this version, or that fails with a negative errno.
class VersionDriver : public ScriptedDriver {
  public:
    VersionDriver(std::uint32_t version, std::uint32_t caps, int error = 0) {
        onIoctl([=](unsigned long cmd, void *arg) {
            if (cmd == MINIB_GET_VERSION) {
                static_cast<minib_get_version *>(arg)->abi_version = version;
                static_cast<minib_get_version *>(arg)->caps = caps;
                return error;
            }
            return 0;
        });
    }
};

template <class F> int errorOf(F function) {
    try {
        function();
    } catch (const std::system_error &e) {
        return e.code().value();
    }
    return 0;
}

} // namespace

TEST(ProcessState, InstallOnlyOnce) {
    EXPECT_FALSE(ProcessState::isOpen());
    EXPECT_THROW(ProcessState::install(nullptr), std::invalid_argument);
    EXPECT_FALSE(ProcessState::isOpen());
    ScriptedDriver::install();
    EXPECT_TRUE(ProcessState::isOpen());
    EXPECT_THROW(ScriptedDriver::install(), std::logic_error);
}

TEST(ProcessState, KnowsTheVersion) {
    std::uint32_t version = MINIB_VERSION(MINIB_ABI_VERSION_MAJOR, 77);
    ProcessState::install(std::make_unique<VersionDriver>(version, 0b101));
    EXPECT_EQ(ProcessState::abiVersion(), version);
    EXPECT_TRUE(ProcessState::hasCapabilities(0b100));
    EXPECT_FALSE(ProcessState::hasCapabilities(0b010));
    EXPECT_NE(ProcessState::base(), nullptr);
}

TEST(ProcessState, OtherMajorVersionThrows) {
    std::uint32_t version = MINIB_VERSION(MINIB_ABI_VERSION_MAJOR + 1, 0);
    EXPECT_THROW(ProcessState::install(std::make_unique<VersionDriver>(version, 0)),
                 std::runtime_error);
    EXPECT_FALSE(ProcessState::isOpen());
}

TEST(ProcessState, FailingDriverThrows) {
    EXPECT_EQ(errorOf([] {
                  ProcessState::install(std::make_unique<VersionDriver>(
                      MINIB_ABI_VERSION, 0, -ENOTTY));
              }),
              ENOTTY);
    EXPECT_FALSE(ProcessState::isOpen());
}

TEST(ThreadPool, StartsAndStopsItsThreads) {
    auto &driver = ScriptedDriver::install();
    ProcessState::startThreadPool(3);
    EXPECT_TRUE(driver.waitFor(MBC_ENTER_LOOPER, 3));
    EXPECT_FALSE(ProcessState::isStopping());
    EXPECT_FALSE(ThreadContext::isLooper());
    ProcessState::stopThreadPool();
    // It joined them.
    EXPECT_TRUE(ProcessState::isStopping());
    EXPECT_EQ(driver.count(MBC_ENTER_LOOPER), 3u);
    EXPECT_EQ(driver.count(MBC_EXIT_LOOPER), 3u);
    EXPECT_EQ(driver.threadExits(), 3u);
    EXPECT_THROW(ProcessState::startThreadPool(1), std::logic_error);
}

TEST(ThreadPool, StopWakesTheLoopers) {
    auto &driver = ScriptedDriver::install();
    std::atomic<int> wakeups = 0;
    driver.onIoctl([&](unsigned long cmd, void *) {
        wakeups += cmd == MINIB_RETURN_FROM_LOOPER;
        return 0;
    });
    ProcessState::requestStop();
    EXPECT_EQ(wakeups, 1);
    // A thread that enters now leaves at once.
    ThreadContext::enterThreadPool();
    EXPECT_FALSE(ThreadContext::isLooper());
    EXPECT_EQ(driver.count(MBC_EXIT_LOOPER), 1u);
    driver.onIoctl(nullptr);
}

// It would wait for itself.
TEST(ThreadPool, CannotBeStoppedFromItsOwnThread) {
    class Stopper : public Binder {
      public:
        std::unique_ptr<Parcel> transact(std::uint32_t, std::unique_ptr<Parcel>,
                                         std::uint32_t) override {
            EXPECT_TRUE(ThreadContext::isLooper());
            EXPECT_THROW(ProcessState::stopThreadPool(), std::logic_error);
            return nullptr;
        }
    };
    auto &driver = ScriptedDriver::install();
    auto binder = Binder::create<Stopper>();
    driver.queue(ScriptedDriver::delivery(MBR_TRANSACTION, 0, binder->ref().ref));
    PoolThread thread;
    EXPECT_TRUE(driver.waitFor(MBC_REPLY));
}

TEST(KernelDriver, MissingDeviceThrows) {
    EXPECT_EQ(errorOf([] { KernelDriver driver("/nonexistent"); }), ENOENT);
}

// /dev/null opens, but doesn't know the ioctls and can't be mapped.
TEST(KernelDriver, ReportsErrors) {
    KernelDriver driver("/dev/null");
    minib_ping ping = {};
    EXPECT_EQ(driver.ioctl(MINIB_PING, &ping), -ENOTTY);
    EXPECT_NE(errorOf([&] { driver.mmap(4096); }), 0);
}

namespace {

class FakeManager : public ContextManager {
  public:
    bool registerService(std::string_view name,
                         std::shared_ptr<Binder> service) override {
        mName = name;
        mService = std::move(service);
        return true;
    }
    std::shared_ptr<Binder> getService(std::string_view name) override {
        return name == mName ? mService : nullptr;
    }
    std::optional<std::vector<std::string>> getServiceNames() override {
        return std::vector<std::string>{ mName };
    }

  private:
    std::string mName;
    std::shared_ptr<Binder> mService;
};

} // namespace

TEST(Services, UseTheInstalledContextManager) {
    Services::install(std::make_unique<FakeManager>());
    EXPECT_THROW(Services::install(std::make_unique<FakeManager>()),
                 std::logic_error);
    auto binder = newBinder();
    EXPECT_TRUE(Services::registerService("name", binder));
    EXPECT_EQ(Services::getService("name"), binder);
    EXPECT_EQ(Services::getService("other"), nullptr);
    EXPECT_EQ(Services::getServiceNames(), (std::vector<std::string>{ "name" }));
    EXPECT_FALSE(ProcessState::isOpen());
}

TEST(ContextManagerProxy, RegistersAService) {
    auto &driver = ScriptedDriver::install();
    Parcel yes;
    yes.writeBoolean(true);
    driver.answerTransaction(driver.setPayload(MBR_REPLY, bytesOf(yes)));
    auto binder = newBinder();
    EXPECT_TRUE(Services::registerService("name", binder));

    auto sent = driver.commands(MBC_TRANSACTION);
    ASSERT_EQ(sent.size(), 1u);
    auto td = sent[0].transaction();
    EXPECT_EQ(td.target.ref, 0u);
    EXPECT_EQ(td.target.type, static_cast<__u32>(MINIB_HANDLE));
    Parcel data = borrow(sent[0].data.data(), sent[0].data.size(),
                         sent[0].offsets.data(), sent[0].offsets.size());
    EXPECT_EQ(data.readString(), "name");
    EXPECT_EQ(data.readBinder(), binder);

    Parcel no;
    no.writeBoolean(false);
    driver.answerTransaction(driver.setPayload(MBR_REPLY, bytesOf(no)));
    EXPECT_FALSE(Services::registerService("name", binder));
}

TEST(ContextManagerProxy, FindsAService) {
    auto &driver = ScriptedDriver::install();
    minib_object_ref ref = { .ref = 9, .type = MINIB_HANDLE, .__pad = 0 };
    auto *p = reinterpret_cast<const std::uint8_t *>(&ref);
    driver.answerTransaction(
        driver.setPayload(MBR_REPLY, { p, p + sizeof(ref) }, { 0 }));
    auto service = Services::getService("name");
    ASSERT_TRUE(service);
    EXPECT_EQ(service->ref().ref, 9u);
    // Nothing was found.
    driver.answerTransaction(
        ScriptedDriver::event(MBR_REPLY, minib_transaction_data()));
    EXPECT_EQ(Services::getService("other"), nullptr);
}

TEST(ContextManagerProxy, ListsTheServices) {
    auto &driver = ScriptedDriver::install();
    std::vector<std::string> names = { "a", "bcd" };
    Parcel content;
    content.writeRange(names);
    driver.answerTransaction(driver.setPayload(MBR_REPLY, bytesOf(content)));
    EXPECT_EQ(Services::getServiceNames(), names);
}

TEST(ContextManagerProxy, FailedCalls) {
    auto &driver = ScriptedDriver::install();
    driver.answerTransaction(ScriptedDriver::event(MBR_DEAD_REPLY));
    EXPECT_FALSE(Services::registerService("name", newBinder()));
    EXPECT_EQ(Services::getService("name"), nullptr);
    EXPECT_FALSE(Services::getServiceNames());
}
