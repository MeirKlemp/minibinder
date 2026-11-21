#ifndef LIBMINIBINDER_THREAD_STATE_H_
#define LIBMINIBINDER_THREAD_STATE_H_

#include "CommandBuffer.h"
#include "Binder.h"
#include "Parcel.h"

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
    void freeBuffer(void *buffer);

    ThreadContext(const ThreadContext &) = delete;
    ThreadContext operator=(const ThreadContext &) = delete;
    ThreadContext(ThreadContext &&) = delete;
    ThreadContext operator=(ThreadContext &&) = delete;

  private:
    ThreadContext()
        : write(MINIB_DEFAULT_WRITE_READ_SIZE),
          read(MINIB_DEFAULT_WRITE_READ_SIZE) {
    }

    bool addWriteBuffer(uint32_t cmd, void *buffer, size_t size);
    std::shared_ptr<Parcel> waitForResponse();
    int talkWithDriver(bool doRecieve = true);
    void executeCommand(uint32_t cmd);

  private:
    CommandBuffer write;
    CommandBuffer read;
};

} // namespace minibinder
#endif
