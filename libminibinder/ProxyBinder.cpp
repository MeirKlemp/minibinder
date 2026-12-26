#include <minibinder/ProxyBinder.h>

#include <minibinder/Parcel.h>
#include <minibinder/ThreadContext.h>

namespace minibinder {

void ProxyBinder::init() {
    ThreadContext::acquireBinder(ref());
    mAcquired = true;
}

ProxyBinder::~ProxyBinder() {
    if (mAcquired)
        ThreadContext::releaseBinder(ref());
}

std::unique_ptr<Parcel>
ProxyBinder::transact(uint32_t code, std::unique_ptr<Parcel> data, uint32_t flags) {
    return ThreadContext::transact(ref(), code, std::move(data), flags);
}

} // namespace minibinder
