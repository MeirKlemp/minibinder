#include "ProcessState.h"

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

    if (isOpened() && devPath == dev)
        return true;

    if (isOpened())
        close();

    fd = ::open(dev, O_RDWR);
    if (fd < 0)
        return false;

    if (ioctl(fd, MINIB_GET_VERSION, &v) < 0) {
        ::close(fd);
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

    this->fd = fd;
    this->devPath = dev;
    this->abiVersion = v.abi_version;
    this->caps = v.caps;
    this->base = base;

    return true;
}

void ProcessState::close() {
    if (!isOpened())
        return;
    ::close(fd);

    fd = -1;
    devPath = 0;
    abiVersion = 0;
    caps = 0;
    base = 0;
}

ProcessState::~ProcessState() {
    close();
}

void ProcessState::hold(std::shared_ptr<Binder> binder) {
    heldBinders.insert(binder);
}
void ProcessState::unhold(std::shared_ptr<Binder> binder) {
    heldBinders.erase(binder);
}
