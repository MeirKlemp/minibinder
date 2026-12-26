#include <minibinder/ProcessState.h>

#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <format>
#include <stdexcept>
#include <system_error>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace minibinder {

struct ProcessState::Impl {
    mutable std::mutex mMutex;

    int mFd = -1;
    std::uint32_t mAbiVersion = 0;
    std::uint32_t mCaps = 0;
    const std::uint8_t *mBase = nullptr;

    std::unordered_set<std::shared_ptr<Binder>> mHeldBinders;

    std::vector<std::thread> mThreads;
    std::atomic<bool> mStopping = false;

    Impl();
};

ProcessState::Impl::Impl() {
    std::lock_guard lock(mMutex);

    int fd = ::open("/dev/minibinder", O_RDWR);
    if (fd < 0)
        throw std::system_error(errno, std::generic_category(),
                                "open /dev/minibinder");

    struct minib_get_version v;
    if (ioctl(fd, MINIB_GET_VERSION, &v) < 0) {
        std::int32_t error = errno;
        ::close(fd);
        throw std::system_error(error, std::generic_category(),
                                "ioctl MINIB_GET_VERSION");
    }

    if (MINIB_VER_MAJOR(MINIB_ABI_VERSION) != MINIB_VER_MAJOR(v.abi_version)) {
        ::close(fd);
        throw std::runtime_error(std::format(
            "ABI mismatch: expected {} - actual {}",
            MINIB_VER_MAJOR(MINIB_ABI_VERSION), MINIB_VER_MAJOR(v.abi_version)));
    }

    const void *base = mmap(NULL, 1024 * 1024, PROT_READ, MAP_PRIVATE, fd, 0);
    if (base == MAP_FAILED) {
        std::int32_t error = errno;
        ::close(fd);
        throw std::system_error(error, std::generic_category(),
                                "mmap /dev/minibinder");
    }

    mFd = fd;
    mAbiVersion = v.abi_version;
    mCaps = v.caps;
    mBase = static_cast<const std::uint8_t *>(base);
}

ProcessState::Impl &ProcessState::impl() {
    static Impl &s = *new Impl();
    return s;
}

int ProcessState::fd() {
    return impl().mFd;
}

const std::uint8_t *ProcessState::base() {
    return impl().mBase;
}

bool ProcessState::hasCapabilities(std::uint32_t capabilities) {
    return impl().mCaps & capabilities;
}

std::uint32_t ProcessState::abiVersion() {
    return impl().mAbiVersion;
}

void ProcessState::startThreadPool(size_t numThreads) {
    auto &s = impl();
    std::lock_guard lock(s.mMutex);
    if (s.mStopping)
        throw std::logic_error("The thread pool was already stopped");
    for (size_t i = 0; i < numThreads; i++)
        s.mThreads.emplace_back([] { ThreadContext::enterThreadPool(); });
}

void ProcessState::requestStop() {
    auto &s = impl();
    std::lock_guard lock(s.mMutex);
    s.mStopping = true;
    if (ioctl(s.mFd, MINIB_RETURN_FROM_LOOPER) < 0)
        throw std::system_error(errno, std::generic_category(),
                                "ioctl MINIB_RETURN_FROM_LOOPER");
}

void ProcessState::stopThreadPool() {
    if (ThreadContext::isLooper())
        throw std::logic_error("stopThreadPool called from a thread of the pool");

    requestStop();

    auto &s = impl();
    std::vector<std::thread> threads;
    {
        std::lock_guard lock(s.mMutex);
        threads = std::exchange(s.mThreads, {});
    }

    for (auto &thread : threads)
        thread.join();
}

bool ProcessState::isStopping() {
    return impl().mStopping;
}

void ProcessState::holdBinder(std::shared_ptr<Binder> binder) {
    auto &s = impl();
    std::lock_guard lock(s.mMutex);
    s.mHeldBinders.insert(binder);
}

void ProcessState::unholdBinder(std::shared_ptr<Binder> binder) {
    auto &s = impl();
    std::lock_guard lock(s.mMutex);
    s.mHeldBinders.erase(binder);
}

} // namespace minibinder
