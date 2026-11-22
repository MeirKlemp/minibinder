#ifndef LIBMINIBINDER_CONTEXT_MANAGER_H_
#define LIBMINIBINDER_CONTEXT_MANAGER_H_

#include "Binder.h"
#include "ProxyBinder.h"
#include "Parcel.h"

#include <memory>
#include <string>

namespace minibinder {

class ContextManager {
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

class ContextManagerProxy : public ContextManager {
  public:
    ContextManagerProxy() : contextManager(std::make_shared<ProxyBinder>(0)) {
    }

    bool registerService(std::string_view name,
                         std::shared_ptr<Binder> service) override {
        auto data = Parcel::builder().write(name).write(service->getRef()).build();
        auto result = contextManager->transact(0, data, 0);
        return true;
    }

    std::shared_ptr<Binder> getService(std::string_view name) override {
        auto data = Parcel::builder().write(name).build();
        contextManager->transact(1, data, 0);
        return nullptr;
    }

  private:
    std::shared_ptr<Binder> contextManager;
};

}; // namespace minibinder

#endif
