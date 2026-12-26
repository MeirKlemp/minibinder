#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <thread>

namespace minibinder {

class Binder;

class MINIB_API ProcessState final {
  public:
    static int fd();
    static const std::uint8_t *base();
    static bool hasCapabilities(std::uint32_t capabilities);
    static std::uint32_t abiVersion();

    static void startThreadPool(size_t numThreads = 15);
    // Asks every thread to leave the thread pool. The pool can't be started again.
    static void requestStop();
    // Calls requestStop() and joins the threads that startThreadPool() started.
    static void stopThreadPool();
    static bool isStopping();

    static void holdBinder(std::shared_ptr<Binder> binder);
    static void unholdBinder(std::shared_ptr<Binder> binder);

    ProcessState() = delete;

  private:
    struct Impl;
    static Impl &impl();
};

} // namespace minibinder
#endif
