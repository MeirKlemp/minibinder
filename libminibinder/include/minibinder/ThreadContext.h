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
    void flushCommands();

    bool isLooper() const {
        return mLooper;
    }
    int getError() const {
        return mError;
    }
    std::optional<std::uint32_t> getCallingPid() const {
        return mCallingPid;
    }
    std::optional<std::uint32_t> getCallingEuid() const {
        return mCallingEuid;
    }

    ThreadContext(const ThreadContext &) = delete;
    ThreadContext operator=(const ThreadContext &) = delete;
    ThreadContext(ThreadContext &&) = delete;
    ThreadContext operator=(ThreadContext &&) = delete;

  private:
    ThreadContext();

    bool addWriteBuffer(std::uint32_t cmd, void *buffer, std::size_t size);
    std::shared_ptr<const Parcel> waitForResponse(bool waitForReply = true);
    void flushCommandsIfNeeded();
    int talkWithDriver(bool doRecieve = true);
    void executeCommand(std::uint32_t cmd);
    bool replyTransaction(std::shared_ptr<const Parcel> reply);
    void loadErrorReason();

  private:
    CommandBuffer mOut;
    CommandBuffer mIn;

    bool mLooper = false;
    bool mSendingTransaction = false;
    int mError = 0;
    std::optional<std::uint32_t> mCallingPid = 0;
    std::optional<std::uint32_t> mCallingEuid = 0;
};

} // namespace minibinder
#endif
