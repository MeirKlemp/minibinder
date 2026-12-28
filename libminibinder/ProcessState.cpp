#include <minibinder/ProcessState.h>

#include <minibinder/Driver.h>
#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

#include <atomic>
#include <format>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace minibinder {

static constexpr std::size_t MMAP_SIZE = 1024 * 1024;

struct ProcessState::Impl {
    mutable std::mutex mutex;

    std::unique_ptr<Driver> driver;
    std::uint32_t abiVersion = 0;
    std::uint32_t capabilities = 0;
    const std::uint8_t *base = nullptr;

    std::unordered_set<std::shared_ptr<Binder>> heldBinders;

    std::vector<std::thread> threads;
    std::atomic<bool> stopping = false;

    explicit Impl(std::unique_ptr<Driver> drv);
};

ProcessState::Impl::Impl(std::unique_ptr<Driver> drv) : driver(std::move(drv)) {
    struct minib_get_version v = {};
    int ret = driver->ioctl(MINIB_GET_VERSION, &v);
    if (ret < 0)
        throw std::system_error(-ret, std::generic_category(),
                                "ioctl MINIB_GET_VERSION");

    if (MINIB_VER_MAJOR(MINIB_ABI_VERSION) != MINIB_VER_MAJOR(v.abi_version))
        throw std::runtime_error(std::format(
            "ABI mismatch: expected {} - actual {}",
            MINIB_VER_MAJOR(MINIB_ABI_VERSION), MINIB_VER_MAJOR(v.abi_version)));

    abiVersion = v.abi_version;
    capabilities = v.caps;
    base = driver->mmap(MMAP_SIZE);
}

ProcessState::Impl &ProcessState::impl() {
    auto p = gImpl.load(std::memory_order_acquire);
    if (p)
        return *p;
    std::lock_guard lock(gMutex);
    p = gImpl.load(std::memory_order_relaxed);
    if (!p) {
        p = new Impl(std::make_unique<KernelDriver>());
        gImpl.store(p, std::memory_order_release);
    }
    return *p;
}

void ProcessState::install(std::unique_ptr<Driver> driver) {
    if (!driver)
        throw std::invalid_argument("driver is null");
    std::lock_guard lock(gMutex);
    if (gImpl.load(std::memory_order_relaxed))
        throw std::logic_error("ProcessState already initialized");
    gImpl.store(new Impl(std::move(driver)), std::memory_order_release);
}

bool ProcessState::isOpen() {
    auto p = gImpl.load(std::memory_order_relaxed);
    return p != nullptr;
}

int ProcessState::ioctl(unsigned long request, void *arg) {
    return impl().driver->ioctl(request, arg);
}

const std::uint8_t *ProcessState::base() {
    return impl().base;
}

bool ProcessState::hasCapabilities(std::uint32_t capabilities) {
    return impl().capabilities & capabilities;
}

std::uint32_t ProcessState::abiVersion() {
    return impl().abiVersion;
}

void ProcessState::startThreadPool(size_t numThreads) {
    auto &s = impl();
    std::lock_guard lock(s.mutex);
    if (s.stopping)
        throw std::logic_error("The thread pool was already stopped");
    for (size_t i = 0; i < numThreads; i++)
        s.threads.emplace_back([] { ThreadContext::enterThreadPool(); });
}

void ProcessState::requestStop() {
    auto &s = impl();
    std::lock_guard lock(s.mutex);
    s.stopping = true;
    int ret = s.driver->ioctl(MINIB_RETURN_FROM_LOOPER);
    if (ret < 0)
        throw std::system_error(-ret, std::generic_category(),
                                "ioctl MINIB_RETURN_FROM_LOOPER");
}

void ProcessState::stopThreadPool() {
    if (ThreadContext::isLooper())
        throw std::logic_error("stopThreadPool called from a thread of the pool");

    requestStop();

    auto &s = impl();
    std::vector<std::thread> threads;
    {
        std::lock_guard lock(s.mutex);
        threads = std::exchange(s.threads, {});
    }

    for (auto &thread : threads)
        thread.join();
}

bool ProcessState::isStopping() {
    return impl().stopping;
}

void ProcessState::holdBinder(std::shared_ptr<Binder> binder) {
    auto &s = impl();
    std::lock_guard lock(s.mutex);
    s.heldBinders.insert(binder);
}

void ProcessState::unholdBinder(std::shared_ptr<Binder> binder) {
    auto &s = impl();
    std::lock_guard lock(s.mutex);
    s.heldBinders.erase(binder);
}

} // namespace minibinder
