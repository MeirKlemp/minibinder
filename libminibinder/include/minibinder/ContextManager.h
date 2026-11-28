#ifndef LIBMINIBINDER_CONTEXT_MANAGER_H_
#define LIBMINIBINDER_CONTEXT_MANAGER_H_

#include <minibinder/Export.h>
#include <minibinder/Binder.h>
#include <minibinder/ProxyBinder.h>
#include <minibinder/Parcel.h>

#include <memory>
#include <string>

namespace minibinder {

class MINIB_API ContextManager {
  public:
    template <class Cls, class... Args> static void initialize(Args... args) {
        inst = new Cls(args...);
    }
    // Must call initialize before calling this.
    static ContextManager &instance() {
        // Throwing an exception if not initialized first.
        return *inst;
    }

    virtual bool registerService(std::string_view name,
                                 std::shared_ptr<Binder> service) = 0;
    virtual std::shared_ptr<Binder> getService(std::string_view name) = 0;

  private:
    static ContextManager *inst;
};

class MINIB_API ContextManagerProxy : public ContextManager {
  public:
    ContextManagerProxy() : contextManager(std::make_shared<ProxyBinder>(0)) {
    }

    bool registerService(std::string_view name,
                         std::shared_ptr<Binder> service) override {
        auto data = Parcel::builder().write(name).write(service->getRef()).build();
        auto result = contextManager->transact(0, data, 0);
        return result != nullptr;
    }

    std::shared_ptr<Binder> getService(std::string_view name) override {
        auto data = Parcel::builder().write(name).build();
        auto result = contextManager->transact(1, data, 0);
        return nullptr;
    }

  private:
    std::shared_ptr<Binder> contextManager;
};

}; // namespace minibinder

#endif
