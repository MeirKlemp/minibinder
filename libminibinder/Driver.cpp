#include <minibinder/Driver.h>

#include <cerrno>
#include <fcntl.h>
#include <system_error>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace minibinder {

KernelDriver::KernelDriver(const char *path)
    : mFd(::open(path, O_RDWR | O_CLOEXEC)) {
    if (mFd < 0)
        throw std::system_error(errno, std::generic_category(), path);
}

KernelDriver::~KernelDriver() {
    if (mBase)
        ::munmap(mBase, mSize);
    ::close(mFd);
}

int KernelDriver::ioctl(unsigned long cmd, void *arg) {
    int ret = ::ioctl(mFd, cmd, arg);
    return ret < 0 ? -errno : ret;
}

const std::uint8_t *KernelDriver::mmap(std::size_t size) {
    void *base = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, mFd, 0);
    if (base == MAP_FAILED)
        throw std::system_error(errno, std::generic_category(), "mmap");
    mBase = base;
    mSize = size;
    return static_cast<const std::uint8_t *>(base);
}

} // namespace minibinder
