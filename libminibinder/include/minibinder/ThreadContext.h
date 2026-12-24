#ifndef LIBMINIBINDER_THREAD_STATE_H_
#define LIBMINIBINDER_THREAD_STATE_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <unistd.h>

namespace minibinder {

class Binder;
class BinderRef;
class Parcel;

class MINIB_API ThreadContext final {
  public:
    static std::unique_ptr<Parcel> transact(BinderRef ref, std::uint32_t code,
                                            std::unique_ptr<Parcel> data,
                                            std::uint32_t flags);
    static void freeBuffer(const std::uint8_t *buffer);
    static void acquireBinder(BinderRef ref);
    static void releaseBinder(BinderRef ref);
    static std::int32_t setContextManager(BinderRef ref);
    static void enterThreadPool();
    static void exitThreadPool();
    static void flushCommands();

    static bool isLooper();
    static pid_t callingPid();
    static uid_t callingUid();

    ThreadContext() = delete;

  private:
    static void writeCommand(std::uint32_t cmd, void *buffer, std::size_t size);
    static std::unique_ptr<Parcel> waitForResponse(bool onlyConfirm = false);
    static void flushCommandsIfNeeded();
    static std::int32_t talkWithDriver(bool doRecieve = true);
    static void executeCommand(std::uint32_t cmd);
    static std::int32_t replyTransaction(std::unique_ptr<Parcel> reply);
    static std::int32_t loadErrorReason();

  private:
    struct Impl;
    static Impl &impl();
};

} // namespace minibinder
#endif
