#include <minibinder/Services.h>

#include <minibinder/ContextManager.h>

#include <stdexcept>

namespace minibinder {

ContextManager &Services::contextManager() {
    auto p = gContextManager.load(std::memory_order_acquire);
    if (p)
        return *p;
    std::lock_guard lock(gMutex);
    p = gContextManager.load(std::memory_order_relaxed);
    if (!p) {
        p = new ContextManagerProxy();
        gContextManager.store(p, std::memory_order_release);
    }
    return *p;
}

void Services::install(std::unique_ptr<ContextManager> contextManager) {
    {
        std::lock_guard lock(gMutex);
        if (!gContextManager.load(std::memory_order_relaxed)) {
            gContextManager.store(contextManager.release(),
                                  std::memory_order_release);
            return;
        }
    }
    throw std::logic_error("ContextManager already initialized");
}

bool Services::registerService(std::string_view name,
                               std::shared_ptr<Binder> service) {
    return contextManager().registerService(name, service);
}

std::shared_ptr<Binder> Services::getService(std::string_view name) {
    return contextManager().getService(name);
}

std::optional<std::vector<std::string>> Services::getServiceNames() {
    return contextManager().getServiceNames();
}

}; // namespace minibinder
