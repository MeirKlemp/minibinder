#ifndef MINIBINDER_TESTS_FAKE_DRIVER_H_
#define MINIBINDER_TESTS_FAKE_DRIVER_H_

#include <minibinder/Driver.h>
#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <cstdint>
#include <memory>
#include <vector>

// A driver that accepts everything and never has anything to read, for tests of
// code that only talks to the driver on the side, such as a Parcel with a proxy
// binder.
class FakeDriver : public minibinder::Driver {
  public:
    // The library uses one driver per process, so all the tests share it.
    static void installOnce() {
        static bool installed = [] {
            minibinder::ProcessState::install(std::make_unique<FakeDriver>());
            return true;
        }();
        (void)installed;
    }

    int ioctl(unsigned long cmd, void *arg) override {
        if (cmd == MINIB_GET_VERSION)
            static_cast<minib_get_version *>(arg)->abi_version = MINIB_ABI_VERSION;
        if (cmd == MINIB_WRITE_READ) {
            auto *wr = static_cast<minib_write_read *>(arg);
            wr->write_consumed = wr->write_size;
            wr->read_consumed = 0;
        }
        return 0;
    }

    const std::uint8_t *mmap(std::size_t size) override {
        mBuffer.resize(size);
        return mBuffer.data();
    }

  private:
    std::vector<std::uint8_t> mBuffer;
};

#endif
