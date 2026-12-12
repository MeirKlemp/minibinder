#ifndef LIBMINIBINDER_THREAD_STATE_H_
#define LIBMINIBINDER_THREAD_STATE_H_

#include <minibinder/Export.h>
#include <minibinder/CommandBuffer.h>
#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>

#include <uapi/minibinder_flags.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>

namespace minibinder {

class CommandBuffer;
class Binder;
class Parcel;

class MINIB_API ThreadContext {
  public:
    static ThreadContext &instance() {
        thread_local ThreadContext inst;
        return inst;
    }

    std::shared_ptr<const Parcel> transact(BinderRef ref, std::uint32_t code,
                                           std::shared_ptr<const Parcel> data,
                                           std::uint32_t flags);
    void freeBuffer(const char *buffer);
    void acquireBinder(BinderRef ref);
    void releaseBinder(BinderRef ref);
    bool setContextManager(BinderRef ref);
    void enterThreadPool();
    void exitThreadPool();

    ThreadContext(const ThreadContext &) = delete;
    ThreadContext operator=(const ThreadContext &) = delete;
    ThreadContext(ThreadContext &&) = delete;
    ThreadContext operator=(ThreadContext &&) = delete;

  private:
    ThreadContext();

    bool addWriteBuffer(std::uint32_t cmd, void *buffer, std::size_t size);
    std::shared_ptr<const Parcel> waitForResponse(bool waitForReply = true);
    int talkWithDriver(bool doRecieve = true);
    void executeCommand(std::uint32_t cmd);
    bool replyTransaction(std::shared_ptr<const Parcel> reply);
    void loadErrorReason();

  private:
    CommandBuffer mOut;
    CommandBuffer mIn;

    int mError;
};

} // namespace minibinder
#endif
