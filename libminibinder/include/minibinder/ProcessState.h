#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <thread>

namespace minibinder {

class Binder;

class MINIB_API ProcessState {
  public:
    static ProcessState &instance() {
        static ProcessState inst;
        return inst;
    }

    int getFd() const {
        std::lock_guard lock(mMutex);
        return mFd;
    }

    void *getBase() const {
        std::lock_guard lock(mMutex);
        return mBase;
    }

    void startThreadPool(size_t numThreads = 15);

    void hold(std::shared_ptr<Binder> binder);
    void unhold(std::shared_ptr<Binder> binder);

    ProcessState(const ProcessState &) = delete;
    ProcessState operator=(const ProcessState &) = delete;
    ProcessState(ProcessState &&) = delete;
    ProcessState operator=(ProcessState &&) = delete;

  private:
    ProcessState();
    ~ProcessState();

    mutable std::mutex mMutex;

    int mFd = -1;
    std::uint32_t mAbiVersion = 0;
    std::uint32_t mCaps = 0;
    void *mBase = nullptr;

    std::unordered_set<std::shared_ptr<Binder>> mHeldBinders;
};

} // namespace minibinder
#endif
