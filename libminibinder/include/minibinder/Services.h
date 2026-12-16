#ifndef LIBMINIBINDER_SERVICES_H_
#define LIBMINIBINDER_SERVICES_H_

#include <minibinder/Export.h>

#include <atomic>
#include <mutex>
#include <memory>
#include <string_view>

namespace minibinder {

class Binder;
class ContextManager;

// Call the context manager. By default it's the ContextManagerProxy.
// To change the default, call install.
class MINIB_API Services final {
  public:
    // Must be called before any of the methods that uses the context manager.
    static void install(std::unique_ptr<ContextManager> contextManager);

    static bool registerService(std::string_view name,
                                std::shared_ptr<Binder> service);

    static std::shared_ptr<Binder> getService(std::string_view name);

    Services() = delete;

  private:
    static ContextManager &contextManager();
    static inline std::mutex gMutex;
    static inline std::atomic<ContextManager *> gContextManager;
};

}; // namespace minibinder

#endif
