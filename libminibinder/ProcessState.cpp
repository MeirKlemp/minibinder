#include <minibinder/ProcessState.h>

#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace minibinder {

ProcessState::ProcessState() {
    struct minib_get_version v;
    int fd;
    void *base;

    std::lock_guard lock(mMutex);

    fd = ::open("/dev/minibinder", O_RDWR);
    if (fd < 0)
        throw;

    if (ioctl(fd, MINIB_GET_VERSION, &v) < 0) {
        ::close(fd);
        throw;
    }

    if (MINIB_VER_MAJOR(MINIB_ABI_VERSION) != MINIB_VER_MAJOR(v.abi_version)) {
        ::close(fd);
        throw;
    }

    base = mmap(NULL, 1024 * 1024, PROT_READ, MAP_PRIVATE, fd, 0);
    if (base == MAP_FAILED) {
        ::close(fd);
        throw;
    }

    this->mFd = fd;
    this->mAbiVersion = v.abi_version;
    this->mCaps = v.caps;
    this->mBase = base;
}

ProcessState::~ProcessState() {
    mHeldBinders.clear();
    // TODO: join threads
    ::close(mFd);
}

void ProcessState::startThreadPool(size_t numThreads) {
    for (size_t i = 0; i < numThreads; i++) {
        std::thread thread([] { ThreadContext::instance().enterThreadPool(); });
        thread.detach();
    }
}

void ProcessState::hold(std::shared_ptr<Binder> binder) {
    std::lock_guard lock(mMutex);
    mHeldBinders.insert(binder);
}

void ProcessState::unhold(std::shared_ptr<Binder> binder) {
    std::lock_guard lock(mMutex);
    mHeldBinders.erase(binder);
}

} // namespace minibinder
