#ifndef LIBMINIBINDER_PROCESS_STATE_H_
#define LIBMINIBINDER_PROCESS_STATE_H_

#include <stdint.h>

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

    ProcessState(const ProcessState &) = delete;
    ProcessState operator=(const ProcessState &) = delete;
    ProcessState(ProcessState &&) = delete;
    ProcessState operator=(ProcessState &&) = delete;

  private:
    ProcessState() = default;
    ~ProcessState();

    const char *devPath = 0;
    int fd = -1;
    uint32_t abiVersion = 0;
    uint32_t caps = 0;
    void *base = 0;
};

} // namespace minibinder
#endif
