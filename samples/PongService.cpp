#include <minibinder/Binder.h>
#include <minibinder/ContextManager.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>
#include <minibinder/ThreadContext.h>

#include <iostream>

using namespace minibinder;

class PongService : public Binder {

    std::shared_ptr<const Parcel> transact(uint32_t code,
                                           std::shared_ptr<const Parcel> data,
                                           uint32_t flags) override {
        auto &context = ThreadContext::instance();
        std::cout << "PongService: transaction from " << *context.getCallingPid()
                  << ':' << *context.getCallingEuid() << std::endl;
        return data;
    }
};

int main() {
    ProcessState::instance().startThreadPool();

    std::shared_ptr<Binder> pongService = Binder::create<PongService>();
    auto success =
        ContextManager::instance().registerService("PongService", pongService);

    std::cout << "PongService: registered: " << success << std::endl;

    if (!success)
        return 1;

    ThreadContext::instance().enterThreadPool();

    return 0;
}
