#include <minibinder/ProxyBinder.h>

#include <minibinder/ThreadContext.h>

namespace minibinder {

void ProxyBinder::init() {
    ThreadContext::acquireBinder(ref());
}

ProxyBinder::~ProxyBinder() {
    ThreadContext::releaseBinder(ref());
}

std::shared_ptr<Parcel>
ProxyBinder::transact(uint32_t code, std::shared_ptr<Parcel> data, uint32_t flags) {
    return ThreadContext::transact(ref(), code, data, flags);
}

} // namespace minibinder
