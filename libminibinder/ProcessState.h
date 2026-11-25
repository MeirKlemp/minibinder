#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include "Binder.h"

#include <cstdint>
#include <memory>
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
    void close();

    bool isOpened() const {
        return fd >= 0;
    }
    int getFd() const {
        return fd;
    }
    void *getBase() const {
        return base;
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

    const char *devPath = 0;
    int fd = -1;
    std::uint32_t abiVersion = 0;
    std::uint32_t caps = 0;
    void *base = 0;

    std::unordered_set<std::shared_ptr<Binder>> heldBinders;
};

} // namespace minibinder
#endif
