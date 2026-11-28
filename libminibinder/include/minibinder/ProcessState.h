#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>

namespace minibinder {

class Binder;

class MINIB_API ProcessState {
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
        closeLocked();
    }

    bool isOpened() const {
        std::lock_guard lock(mMutex);
        return isOpenedLocked();
    }
    int getFd() const {
        std::lock_guard lock(mMutex);
        return mFd;
    }
    void *getBase() const {
        std::lock_guard lock(mMutex);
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

    void closeLocked();
    int isOpenedLocked() const {
        return mFd >= 0;
    }

    mutable std::mutex mMutex;

    const char *mDevPath = nullptr;
    int mFd = -1;
    std::uint32_t mAbiVersion = 0;
    std::uint32_t mCaps = 0;
    void *mBase = nullptr;

    std::unordered_set<std::shared_ptr<Binder>> mHeldBinders;
};

} // namespace minibinder
#endif
