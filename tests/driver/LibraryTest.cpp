// libminibinder on the real driver, with a service in another process. What the
// library writes and reads in detail is checked by the unit tests.
#include "Fixtures.h"

#include <minibinder/Binder.h>
#include <minibinder/Driver.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>
#include <minibinder/Services.h>
#include <minibinder/ThreadContext.h>

#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <system_error>

using namespace minibinder;

namespace {

enum Code : std::uint32_t {
    ECHO,
    THROW,
    FAIL_WITH_EPERM,
    WHO_CALLS,
    CALL_BACK, // Calls ECHO of the binder in the data, with "from the service".
    KEEP,      // Keeps the binder in the data, until DROP.
    CALL_KEPT, // Like CALL_BACK, with the kept binder.
    DROP,
    DIE,
};

std::unique_ptr<Parcel> parcelOf(std::string_view text) {
    auto parcel = std::make_unique<Parcel>();
    parcel->writeString(text);
    return parcel;
}

class EchoBinder : public Binder {
  public:
    std::unique_ptr<Parcel> transact(std::uint32_t code,
                                     std::unique_ptr<Parcel> data,
                                     std::uint32_t) override {
        auto reply = std::make_unique<Parcel>();
        switch (code) {
        case ECHO:            return data;
        case THROW:           throw std::runtime_error("THROW");
        case FAIL_WITH_EPERM: reply->setError(-EPERM); break;
        case WHO_CALLS:
            reply->writeInt32(ThreadContext::callingPid());
            reply->writeUint32(ThreadContext::callingUid());
            break;
        case CALL_BACK:
            return data->readBinder()->transact(ECHO, parcelOf("from the service"),
                                                0);
        case KEEP: {
            std::lock_guard lock(mMutex);
            mKept = data->readBinder();
            break;
        }
        case CALL_KEPT: {
            std::shared_ptr<Binder> kept;
            {
                std::lock_guard lock(mMutex);
                kept = mKept;
            }
            return kept->transact(ECHO, parcelOf("from the service"), 0);
        }
        case DROP: {
            std::lock_guard lock(mMutex);
            mKept.reset();
            break;
        }
        case DIE: _exit(0);
        }
        return reply;
    }

  private:
    std::mutex mMutex;
    std::shared_ptr<Binder> mKept;
};

// The other side of ContextManagerProxy.
class ManagerBinder : public Binder {
  public:
    std::unique_ptr<Parcel> transact(std::uint32_t code,
                                     std::unique_ptr<Parcel> data,
                                     std::uint32_t) override {
        std::lock_guard lock(mMutex);
        auto reply = std::make_unique<Parcel>();
        if (code == 2) {
            std::vector<std::string> names;
            for (const auto &[name, service] : mServices)
                names.push_back(name);
            reply->writeRange(names);
            return reply;
        }
        auto name = data->readString().value_or("");
        if (code == 0)
            reply->writeBoolean(mServices.emplace(name, data->readBinder()).second);
        else if (auto it = mServices.find(name); it != mServices.end())
            reply->writeBinder(it->second);
        return reply;
    }

  private:
    std::mutex mMutex;
    std::map<std::string, std::shared_ptr<Binder>> mServices;
};

// Runs body in a process that uses the library, and then keeps its threads in the
// pool until the end of the test. This process may use the library only after it
// forked all of them.
class LibraryPeer {
  public:
    explicit LibraryPeer(std::function<void()> body)
        : mProcess([this, body = std::move(body)] {
              ProcessState::startThreadPool(2);
              body();
              mControl.send();
              mControl.receive(15000);
              ProcessState::stopThreadPool();
          }) {
        mControl.receive();
    }
    ~LibraryPeer() {
        mControl.send();
    }

  private:
    Channel mControl;
    Process mProcess;
};

class Library : public testing::Test {
  protected:
    static std::shared_ptr<Binder> echo() {
        auto service = Services::getService("echo");
        if (!service)
            throw std::runtime_error("the service wasn't found");
        return service;
    }
    static std::unique_ptr<Parcel>
    withBinder(const std::shared_ptr<Binder> &binder) {
        auto data = std::make_unique<Parcel>();
        data->writeBinder(binder);
        return data;
    }

    LibraryPeer manager{ [] {
        static auto binder = Binder::create<ManagerBinder>();
        ASSERT_EQ(ThreadContext::setContextManager(binder->ref()), 0);
    } };
    LibraryPeer service{ [] {
        ASSERT_TRUE(
            Services::registerService("echo", Binder::create<EchoBinder>()));
    } };
};

} // namespace

TEST_F(Library, FindsServices) {
    EXPECT_TRUE(Services::getService("echo"));
    EXPECT_FALSE(Services::getService("other"));
    EXPECT_FALSE(Services::registerService("echo", Binder::create<EchoBinder>()));
    EXPECT_TRUE(Services::registerService("mine", Binder::create<EchoBinder>()));
    EXPECT_EQ(Services::getServiceNames(),
              (std::vector<std::string>{ "echo", "mine" }));
}

TEST_F(Library, CallsAService) {
    auto reply = echo()->transact(ECHO, parcelOf("hello"), 0);
    EXPECT_EQ(reply->error(), 0);
    EXPECT_EQ(reply->readString(), "hello");
}

TEST_F(Library, FreesWhatItReceives) {
    auto service = echo();
    std::vector<std::uint32_t> numbers(50000);
    std::iota(numbers.begin(), numbers.end(), 0);
    // Together much more than both buffers.
    for (int i = 0; i < 50; i++) {
        auto data = std::make_unique<Parcel>();
        data->writeRange(numbers);
        auto reply = service->transact(ECHO, std::move(data), 0);
        ASSERT_EQ(reply->error(), 0) << i;
        ASSERT_TRUE(reply->readRange<std::vector<std::uint32_t>>() == numbers);
    }
}

TEST_F(Library, ErrorsReachTheCaller) {
    auto service = echo();
    EXPECT_EQ(service->transact(THROW, parcelOf(""), 0)->error(), -EIO);
    EXPECT_EQ(service->transact(FAIL_WITH_EPERM, parcelOf(""), 0)->error(), -EPERM);
    auto big = std::make_unique<Parcel>();
    big->writeRange(std::vector<std::uint8_t>(2 * MAX_MAP_SIZE));
    EXPECT_EQ(service->transact(ECHO, std::move(big), 0)->error(), -EINVAL);
    // And it still works.
    EXPECT_EQ(service->transact(ECHO, parcelOf("a"), 0)->readString(), "a");
}

TEST_F(Library, ServiceKnowsItsCaller) {
    auto reply = echo()->transact(WHO_CALLS, parcelOf(""), 0);
    EXPECT_EQ(reply->readInt32(), getpid());
    EXPECT_EQ(reply->readUint32(), geteuid());
}

// Without any threads in the pool, so only the thread that waits can take it.
TEST_F(Library, ServiceCallsBackIntoTheWaitingThread) {
    auto binder = Binder::create<EchoBinder>();
    auto reply = echo()->transact(CALL_BACK, withBinder(binder), 0);
    EXPECT_EQ(reply->error(), 0);
    EXPECT_EQ(reply->readString(), "from the service");
}

TEST_F(Library, BinderComesBackAsItself) {
    auto binder = Binder::create<EchoBinder>();
    auto reply = echo()->transact(ECHO, withBinder(binder), 0);
    EXPECT_EQ(reply->readBinder(), binder);
}

TEST_F(Library, KeptBinderStaysAliveUntilItIsDropped) {
    ProcessState::startThreadPool(1);
    auto service = echo();
    std::shared_ptr<Binder> binder = Binder::create<EchoBinder>();
    std::weak_ptr<Binder> weak = binder;
    EXPECT_EQ(service->transact(KEEP, withBinder(binder), 0)->error(), 0);
    binder.reset();
    EXPECT_FALSE(weak.expired());
    EXPECT_EQ(service->transact(CALL_KEPT, parcelOf(""), 0)->readString(),
              "from the service");
    EXPECT_EQ(service->transact(DROP, parcelOf(""), 0)->error(), 0);
    for (int i = 0; i < DEFAULT_TIMEOUT_MS && !weak.expired(); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_TRUE(weak.expired());
    ProcessState::stopThreadPool();
}

TEST_F(Library, SeveralThreadsCanCall) {
    auto service = echo();
    std::vector<std::unique_ptr<Thread>> threads;
    for (int i = 0; i < 4; i++)
        threads.push_back(std::make_unique<Thread>([&, i] {
            for (int j = 0; j < 100; j++) {
                auto text = std::to_string(i) + " " + std::to_string(j);
                auto reply = service->transact(ECHO, parcelOf(text), 0);
                ASSERT_EQ(reply->error(), 0);
                ASSERT_EQ(reply->readString(), text);
            }
        }));
    for (auto &thread : threads)
        thread->join();
}

TEST(LibraryAlone, WithoutAContextManager) {
    EXPECT_FALSE(Services::getService("echo"));
    EXPECT_FALSE(Services::getServiceNames());
    EXPECT_FALSE(Services::registerService("mine", Binder::create<EchoBinder>()));
}

TEST(LibraryAlone, BlockedPoolStops) {
    ProcessState::startThreadPool(3);
    std::this_thread::sleep_for(std::chrono::milliseconds(QUIET_MS));
    ProcessState::stopThreadPool();
}

TEST(LibraryAlone, DeviceInUseThrows) {
    KernelDriver driver;
    EXPECT_NE(driver.mmap(4096), nullptr);
    minib_ping ping = { .in = 1, .out = 0 };
    EXPECT_EQ(driver.ioctl(MINIB_PING, &ping), 0);
    EXPECT_EQ(ping.out, 2u);
    try {
        KernelDriver second;
        ADD_FAILURE() << "opened twice";
    } catch (const std::system_error &e) {
        EXPECT_EQ(e.code().value(), EBUSY);
    }
}

TEST(LibraryAlone, DeadServiceIsAnError) {
    Process process([] {
        static auto binder = Binder::create<EchoBinder>();
        ASSERT_EQ(ThreadContext::setContextManager(binder->ref()), 0);
        ThreadContext::enterThreadPool();
    });
    auto service = Binder::at({ 0, MINIB_HANDLE });
    for (int i = 0; i < DEFAULT_TIMEOUT_MS; i++) {
        if (!service->transact(ECHO, parcelOf("a"), 0)->error())
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(service->transact(DIE, parcelOf(""), 0)->error(), -ESRCH);
}
