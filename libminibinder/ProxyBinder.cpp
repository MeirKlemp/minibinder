#include <minibinder/ProxyBinder.h>

#include <minibinder/ThreadContext.h>

#include <string.h>

using namespace minibinder;

std::shared_ptr<const Parcel>
ProxyBinder::transact(uint32_t code, std::shared_ptr<const Parcel> data,
                      uint32_t flags) {
    return ThreadContext::instance().transact(getRef(), code, data, flags);
}
