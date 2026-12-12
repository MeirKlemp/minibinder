#ifndef LIBMINIBINDER_CONTEXT_MANAGER_H_
#define LIBMINIBINDER_CONTEXT_MANAGER_H_

#include <minibinder/Export.h>
#include <minibinder/Binder.h>
#include <minibinder/ProxyBinder.h>
#include <minibinder/Parcel.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace minibinder {

class MINIB_API ContextManager {
  public:
    template <std::derived_from<ContextManager> Cls, class... Args>
    static void initialize(Args &&...args) {
        auto temp = std::make_unique<Cls>(std::forward<Args>(args)...);
        {
            std::lock_guard lock(gMutex);
            if (!gInstance.load(std::memory_order_relaxed)) {
                gInstance.store(temp.release(), std::memory_order_release);
                return;
            }
        }
        throw std::logic_error("ContextManager already initialized");
    }

    // If called before initialized, initialize ContextManagerProxy.
    static ContextManager &instance();

    virtual bool registerService(std::string_view name,
                                 std::shared_ptr<Binder> service) = 0;
    virtual std::shared_ptr<Binder> getService(std::string_view name) = 0;

    virtual ~ContextManager() {};

  private:
    static inline std::mutex gMutex;
    static inline std::atomic<ContextManager *> gInstance;
};

class MINIB_API ContextManagerProxy : public ContextManager {
  public:
    ContextManagerProxy() : mContextBinder(Binder::create<ProxyBinder>(0)) {
    }

    bool registerService(std::string_view name,
                         std::shared_ptr<Binder> service) override {
        auto data = Parcel::builder().write(name).write(service->getRef()).build();
        auto result = mContextBinder->transact(0, data, 0);
        return result != nullptr;
    }

    std::shared_ptr<Binder> getService(std::string_view name) override {
        auto data = Parcel::builder().write(name).build();
        auto result = mContextBinder->transact(1, data, 0);
        if (!result)
            return nullptr;
        auto serviceRef = result->reader().read<BinderRef>();
        if (!serviceRef)
            return nullptr;
        return Binder::at(*serviceRef);
    }

  private:
    std::shared_ptr<Binder> mContextBinder;
};

}; // namespace minibinder

#endif
