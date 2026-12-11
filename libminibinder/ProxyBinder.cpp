#include <minibinder/ProxyBinder.h>

#include <minibinder/ThreadContext.h>

namespace minibinder {

void ProxyBinder::init() {
    ThreadContext::instance().acquireBinder(getRef());
}

ProxyBinder::~ProxyBinder() {
    ThreadContext::instance().releaseBinder(getRef());
}

std::shared_ptr<const Parcel>
ProxyBinder::transact(uint32_t code, std::shared_ptr<const Parcel> data,
                      uint32_t flags) {
    return ThreadContext::instance().transact(getRef(), code, data, flags);
}

} // namespace minibinder
