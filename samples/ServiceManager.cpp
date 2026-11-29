#include <minibinder/Binder.h>
#include <minibinder/ContextManager.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>
#include <minibinder/ProxyBinder.h>
#include <minibinder/ThreadContext.h>

#include <iostream>
#include <mutex>
#include <string>
#include <unordered_map>

using namespace minibinder;

class ContextManagerImpl : public ContextManager {
    class ContextManagerBinder;

  public:
    ContextManagerImpl() {
        bool success =
            ThreadContext::instance().setContextManager(mBinder->getRef());
        std::cout << "ServiceManager: Registered: " << success << std::endl;
        if (!success)
            throw;
    }

    bool registerService(std::string_view name,
                         std::shared_ptr<Binder> service) override {
        std::cout << "ServiceManager: register service: " << name << std::endl;
        std::lock_guard lock(mMutex);
        std::string n = std::string(name);
        if (mBinders.contains(n))
            return false;
        mBinders[std::move(n)] = service;
        return true;
    }

    std::shared_ptr<Binder> getService(std::string_view name) override {
        std::cout << "ServiceManager: get service: " << name << std::endl;
        std::lock_guard lock(mMutex);
        auto it = mBinders.find(std::string(name));
        if (it == mBinders.end())
            return nullptr;
        return it->second;
    }

  private:
    std::shared_ptr<ContextManagerBinder> mBinder =
        std::make_shared<ContextManagerBinder>();
    std::mutex mMutex;
    std::unordered_map<std::string, std::shared_ptr<Binder>> mBinders;

  private:
    class ContextManagerBinder : public Binder {

        std::shared_ptr<const Parcel> transact(uint32_t code,
                                               std::shared_ptr<const Parcel> data,
                                               uint32_t flags) override {
            if (!data)
                return nullptr;
            switch (code) {
            case 0: {
                auto reader = data->reader();
                auto nameOpt = reader.read<std::string>();
                if (!nameOpt)
                    return nullptr;
                auto serviceRefOpt = reader.read<BinderRef>();
                if (!serviceRefOpt)
                    return nullptr;
                auto service =
                    serviceRefOpt->type == MINIB_PTR
                        ? Binder::at(serviceRefOpt.value())
                        : std::make_shared<ProxyBinder>(serviceRefOpt->ref);
                if (!service)
                    return nullptr;
                bool success = ContextManager::instance().registerService(
                    nameOpt.value(), service);
                return Parcel::builder().write(success).build();
            }
            case 1: {
                auto reader = data->reader();
                auto nameOpt = reader.read<std::string>();
                if (!nameOpt)
                    return nullptr;
                auto service =
                    ContextManager::instance().getService(nameOpt.value());
                if (!service)
                    return nullptr;
                return Parcel::builder().write(service->getRef()).build();
            }
            default: return nullptr;
            }
            return nullptr;
        }
    };
};

int main() {

    ProcessState::instance().open();

    ContextManager::initialize<ContextManagerImpl>();

    return 0;
}
