#include <minibinder/ProxyBinder.h>

#include <minibinder/ThreadContext.h>

namespace minibinder {

void ProxyBinder::init() {
    ThreadContext::acquireBinder(getRef());
}

ProxyBinder::~ProxyBinder() {
    ThreadContext::releaseBinder(getRef());
}

std::shared_ptr<const Parcel>
ProxyBinder::transact(uint32_t code, std::shared_ptr<const Parcel> data,
                      uint32_t flags) {
    return ThreadContext::transact(getRef(), code, data, flags);
}

} // namespace minibinder
