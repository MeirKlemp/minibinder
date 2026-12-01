#include <minibinder/ContextManager.h>

namespace minibinder {

ContextManager &ContextManager::instance() {
    auto p = gInstance.load(std::memory_order_acquire);
    if (p)
        return *p;
    std::lock_guard lock(gMutex);
    p = gInstance.load(std::memory_order_relaxed);
    if (!p) {
        p = new ContextManagerProxy();
        gInstance.store(p, std::memory_order_release);
    }
    return *p;
}

} // namespace minibinder
