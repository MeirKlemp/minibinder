#include <minibinder/Binder.h>
#include <minibinder/ContextManager.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>
#include <minibinder/Services.h>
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
        bool success = ThreadContext::setContextManager(mBinder->ref());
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
        Binder::create<ContextManagerBinder>();
    std::mutex mMutex;
    std::unordered_map<std::string, std::shared_ptr<Binder>> mBinders;

  private:
    class ContextManagerBinder : public Binder {
        std::shared_ptr<Parcel> transact(uint32_t code,
                                         std::shared_ptr<Parcel> data,
                                         uint32_t flags) override {
            if (!data)
                return nullptr;
            switch (code) {
            case 0: {
                auto name = data->readRange<std::string>();
                if (!name)
                    return nullptr;
                auto service = data->readBinder();
                if (!service)
                    return nullptr;

                bool success = Services::registerService(*name, service);

                auto result = std::make_shared<Parcel>();
                result->writeBoolean(success);
                return result;
            }
            case 1: {
                auto name = data->readRange<std::string>();
                if (!name)
                    return nullptr;

                auto service = Services::getService(*name);
                if (!service)
                    return nullptr;

                auto result = std::make_shared<Parcel>();
                result->writeBinder(service);
                return result;
            }
            default: return nullptr;
            }
            return nullptr;
        }
    };
};

int main() {

    Services::install(std::make_unique<ContextManagerImpl>());

    ProcessState::startThreadPool();

    ThreadContext::enterThreadPool();

    return 0;
}
