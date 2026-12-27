#ifndef LIBMINIBINDER_DRIVER_H_
#define LIBMINIBINDER_DRIVER_H_

#include <minibinder/Export.h>

#include <cstddef>
#include <cstdint>

namespace minibinder {

// What the library needs from /dev/minibinder. Tests can implement it and pass it
// to ProcessState::install. Must be thread safe.
class MINIB_API Driver {
  public:
    virtual ~Driver() = default;

    // Returns 0, or a negative errno on failure.
    virtual int ioctl(unsigned long cmd, void *arg = nullptr) = 0;

    // Maps the receive buffer. Called once, throws on failure. The memory must stay
    // valid as long as the driver.
    virtual const std::uint8_t *mmap(std::size_t size) = 0;
};

class MINIB_API KernelDriver : public Driver {
  public:
    explicit KernelDriver(const char *path = "/dev/minibinder");
    ~KernelDriver() override;

    KernelDriver(const KernelDriver &) = delete;
    KernelDriver &operator=(const KernelDriver &) = delete;

    int ioctl(unsigned long cmd, void *arg = nullptr) override;

    const std::uint8_t *mmap(std::size_t size) override;

  private:
    int mFd;
    void *mBase = nullptr;
    std::size_t mSize = 0;
};

} // namespace minibinder
#endif
