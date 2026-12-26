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
    auto data = std::make_unique<Parcel>();
    data->writeString(name);
    data->writeBinder(service);
    auto result = mContextBinder->transact(0, std::move(data), 0);
    if (!result || result->error())
        return false;
    auto success = result->readBoolean();
    return success && *success;
}

std::shared_ptr<Binder> ContextManagerProxy::getService(std::string_view name) {
    auto data = std::make_unique<Parcel>();
    data->writeString(name);
    auto result = mContextBinder->transact(1, std::move(data), 0);
    if (!result || result->error())
        return nullptr;
    return result->readBinder();
}

std::optional<std::vector<std::string>> ContextManagerProxy::getServiceNames() {
    auto result = mContextBinder->transact(2, std::make_unique<Parcel>(), 0);
    if (!result || result->error())
        return std::nullopt;
    return result->readRange<std::vector<std::string>>();
}

} // namespace minibinder
