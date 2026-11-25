#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include "Binder.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>

namespace minibinder {

class ProcessState {
  public:
    static ProcessState &instance() {
        static ProcessState inst;
        return inst;
    }

    inline bool open() {
        return openAt("/dev/minibinder");
    }
    bool openAt(const char *dev);
    void close() {
        std::lock_guard lock(mMutex);
        closeLockless();
    }

    bool isOpened() const {
        return mFd >= 0;
    }
    int getFd() const {
        return mFd;
    }
    void *getBase() const {
        return mBase;
    }

    void hold(std::shared_ptr<Binder> binder);
    void unhold(std::shared_ptr<Binder> binder);

    ProcessState(const ProcessState &) = delete;
    ProcessState operator=(const ProcessState &) = delete;
    ProcessState(ProcessState &&) = delete;
    ProcessState operator=(ProcessState &&) = delete;

  private:
    ProcessState() = default;
    ~ProcessState();

    void closeLockless();

    mutable std::mutex mMutex;

    const char *volatile mDevPath = nullptr;
    volatile int mFd = -1;
    volatile std::uint32_t mAbiVersion = 0;
    volatile std::uint32_t mCaps = 0;
    void *volatile mBase = nullptr;

    std::unordered_set<std::shared_ptr<Binder>> mHeldBinders;
};

} // namespace minibinder
#endif
