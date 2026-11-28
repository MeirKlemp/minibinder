#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

using namespace minibinder;

bool ProcessState::openAt(const char *dev) {
    struct minib_get_version v;
    int fd;
    void *base;

    std::lock_guard lock(mMutex);

    if (isOpenedLocked() && mDevPath == dev)
        return true;

    if (isOpenedLocked())
        closeLocked();

    fd = ::open(dev, O_RDWR);
    if (fd < 0)
        return false;

    if (ioctl(fd, MINIB_GET_VERSION, &v) < 0) {
        ::close(fd);
        return false;
    }

    if (MINIB_VER_MAJOR(MINIB_ABI_VERSION) != MINIB_VER_MAJOR(v.abi_version)) {
        ::close(fd);
        return false;
    }

    base = mmap(NULL, 1024 * 1024, PROT_READ, MAP_PRIVATE, fd, 0);
    if (base == MAP_FAILED) {
        ::close(fd);
        return false;
    }

    this->mFd = fd;
    this->mDevPath = dev;
    this->mAbiVersion = v.abi_version;
    this->mCaps = v.caps;
    this->mBase = base;

    return true;
}

void ProcessState::closeLocked() {
    if (!isOpened())
        return;
    ::close(mFd);

    mFd = -1;
    mDevPath = nullptr;
    mAbiVersion = 0;
    mCaps = 0;
    mBase = nullptr;

    mHeldBinders.clear();
}

ProcessState::~ProcessState() {
    close();
}

void ProcessState::hold(std::shared_ptr<Binder> binder) {
    std::lock_guard lock(mMutex);
    mHeldBinders.insert(binder);
}
void ProcessState::unhold(std::shared_ptr<Binder> binder) {
    std::lock_guard lock(mMutex);
    mHeldBinders.erase(binder);
}
