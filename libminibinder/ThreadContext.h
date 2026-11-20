#ifndef LIBMINIBINDER_THREAD_STATE_H_
#define LIBMINIBINDER_THREAD_STATE_H_

#include "Parcel.h"
#include "Binder.h"

#include <uapi/minibinder_flags.h>

#include <memory>
#include <stdint.h>
#include <string.h>
#include <thread>

namespace minibinder {

class ThreadContext {
  public:
    static ThreadContext &instance() {
        thread_local ThreadContext inst;
        return inst;
    }

    std::shared_ptr<Parcel> transact(BinderRef ref, uint32_t code,
                                     std::shared_ptr<const Parcel> data,
                                     uint32_t flags);

    ThreadContext(const ThreadContext &) = delete;
    ThreadContext operator=(const ThreadContext &) = delete;
    ThreadContext(ThreadContext &&) = delete;
    ThreadContext operator=(ThreadContext &&) = delete;

  private:
    ThreadContext() {
        memset(write, 0, writeSize);
        memset(write, 0, readSize);
    }

    bool addWriteBuffer(uint32_t cmd, void *buffer, size_t size);
    std::shared_ptr<Parcel> waitForResponse();
    void talkWithDriver();
    void handleReadBuffer();

  private:
    constexpr static uint32_t writeSize = MINIB_DEFAULT_WRITE_READ_SIZE;
    constexpr static uint32_t readSize = MINIB_DEFAULT_WRITE_READ_SIZE;

    char write[writeSize];
    char read[readSize];

    uint32_t bytesToWrite = 0;
    uint32_t bytesToRead = 0;
};

} // namespace minibinder
#endif
