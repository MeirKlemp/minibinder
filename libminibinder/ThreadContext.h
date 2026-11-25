#ifndef LIBMINIBINDER_THREAD_STATE_H_
#define LIBMINIBINDER_THREAD_STATE_H_

#include "CommandBuffer.h"
#include "Binder.h"
#include "Parcel.h"

#include <uapi/minibinder_flags.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>

namespace minibinder {

class ThreadContext {
  public:
    static ThreadContext &instance() {
        thread_local ThreadContext inst;
        return inst;
    }

    std::shared_ptr<Parcel> transact(Binder::Ref ref, std::uint32_t code,
                                     std::shared_ptr<const Parcel> data,
                                     std::uint32_t flags);
    void freeBuffer(const char *buffer);

    ThreadContext(const ThreadContext &) = delete;
    ThreadContext operator=(const ThreadContext &) = delete;
    ThreadContext(ThreadContext &&) = delete;
    ThreadContext operator=(ThreadContext &&) = delete;

  private:
    ThreadContext()
        : out(MINIB_DEFAULT_WRITE_READ_SIZE), in(MINIB_DEFAULT_WRITE_READ_SIZE) {
    }

    bool addWriteBuffer(std::uint32_t cmd, void *buffer, std::size_t size);
    std::shared_ptr<Parcel> waitForResponse();
    int talkWithDriver(bool doRecieve = true);
    void executeCommand(std::uint32_t cmd);
    bool replyTransaction(std::shared_ptr<Parcel> reply);

  private:
    CommandBuffer out;
    CommandBuffer in;
};

} // namespace minibinder
#endif
