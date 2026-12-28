#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include <minibinder/Export.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <thread>

namespace minibinder {

class Binder;
class Driver;

// The process' connection to the driver. By default it's the KernelDriver.
// To change the default, call install.
class MINIB_API ProcessState final {
  public:
    // Must be called before anything else that uses the driver.
    static void install(std::unique_ptr<Driver> driver);

    static bool isOpen();

    static const std::uint8_t *base();
    static bool hasCapabilities(std::uint32_t capabilities);
    static std::uint32_t abiVersion();

    // Returns 0, or a negative errno on failure.
    static int ioctl(unsigned long request, void *arg = nullptr);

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
    static inline std::mutex gMutex;
    static inline std::atomic<Impl *> gImpl;
};

} // namespace minibinder
#endif
