#include <minibinder/ContextManager.h>

#include <minibinder/Binder.h>
#include <minibinder/ProxyBinder.h>
#include <minibinder/Parcel.h>

namespace minibinder {

ContextManagerProxy::ContextManagerProxy()
    : mContextBinder(Binder::create<ProxyBinder>(0)) {
}

bool ContextManagerProxy::registerService(std::string_view name,
                                          std::shared_ptr<Binder> service) {
    auto data = Parcel::builder().write(name).write(service->getRef()).build();
    auto result = mContextBinder->transact(0, data, 0);
    return result != nullptr;
}

std::shared_ptr<Binder> ContextManagerProxy::getService(std::string_view name) {
    auto data = Parcel::builder().write(name).build();
    auto result = mContextBinder->transact(1, data, 0);
    if (!result)
        return nullptr;
    auto serviceRef = result->reader().read<BinderRef>();
    if (!serviceRef)
        return nullptr;
    return Binder::at(*serviceRef);
}

} // namespace minibinder
