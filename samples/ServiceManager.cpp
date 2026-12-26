#include <minibinder/Binder.h>
#include <minibinder/ContextManager.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>
#include <minibinder/Services.h>
#include <minibinder/ThreadContext.h>

#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace minibinder;

class ContextManagerImpl : public ContextManager {
    class ContextManagerBinder;

  public:
    ContextManagerImpl() {
        std::int32_t error = ThreadContext::setContextManager(mBinder->ref());
        std::cout << "ServiceManager: Registered: " << (error == 0) << std::endl;
        if (error)
            throw std::runtime_error("Error registering ContextManager");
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

    std::optional<std::vector<std::string>> getServiceNames() override {
        std::cout << "ServiceManager: get service names" << std::endl;
        std::lock_guard lock(mMutex);
        std::vector<std::string> names;
        names.reserve(mBinders.size());
        for (const auto &[name, binder] : mBinders)
            names.push_back(name);
        return names;
    }

  private:
    std::shared_ptr<ContextManagerBinder> mBinder =
        Binder::create<ContextManagerBinder>();
    std::mutex mMutex;
    std::unordered_map<std::string, std::shared_ptr<Binder>> mBinders;

  private:
    class ContextManagerBinder : public Binder {
        std::unique_ptr<Parcel> transact(uint32_t code,
                                         std::unique_ptr<Parcel> data,
                                         uint32_t flags) override {
            auto result = std::make_unique<Parcel>();

            if (!data) {
                result->setError(-EINVAL);
                return result;
            }

            switch (code) {
            case 0: {
                auto name = data->readString();
                if (!name) {
                    result->setError(-EINVAL);
                    return result;
                }
                auto service = data->readBinder();
                if (!service) {
                    result->setError(-EINVAL);
                    return result;
                }

                bool success = Services::registerService(*name, service);

                result->writeBoolean(success);
                break;
            }
            case 1: {
                auto name = data->readString();
                if (!name) {
                    result->setError(-EINVAL);
                    return result;
                }

                auto service = Services::getService(*name);
                if (service)
                    result->writeBinder(service);
                break;
            }
            case 2: {
                auto names = Services::getServiceNames();
                if (!names) {
                    result->setError(-EIO);
                    return result;
                }

                result->writeRange(*names);
                break;
            }
            default: result->setError(-ENOTTY); break;
            }

            return result;
        }
    };
};

int main() {

    Services::install(std::make_unique<ContextManagerImpl>());

    ProcessState::startThreadPool();

    ThreadContext::enterThreadPool();

    return 0;
}
