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

class MINIB_API ThreadContext final {
  public:
    static std::shared_ptr<const Parcel>
    transact(BinderRef ref, std::uint32_t code, std::shared_ptr<const Parcel> data,
             std::uint32_t flags);
    static void freeBuffer(const std::uint8_t *buffer);
    static void acquireBinder(BinderRef ref);
    static void releaseBinder(BinderRef ref);
    static bool setContextManager(BinderRef ref);
    static void enterThreadPool();
    static void exitThreadPool();
    static void flushCommands();

    static bool isLooper();
    static int error();
    static std::optional<std::uint32_t> callingPid();
    static std::optional<std::uint32_t> callingUid();

    ThreadContext() = delete;

  private:
    static bool addWriteBuffer(std::uint32_t cmd, void *buffer, std::size_t size);
    static std::shared_ptr<const Parcel> waitForResponse(bool waitForReply = true);
    static void flushCommandsIfNeeded();
    static int talkWithDriver(bool doRecieve = true);
    static void executeCommand(std::uint32_t cmd);
    static bool replyTransaction(std::shared_ptr<const Parcel> reply);
    static void loadErrorReason();

  private:
    struct Impl;
    static Impl &impl();
};

} // namespace minibinder
#endif
