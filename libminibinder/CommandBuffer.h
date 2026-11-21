#ifndef LIBMINIBINDER_COMMAND_BUFFER_H_
#define LIBMINIBINDER_COMMAND_BUFFER_H_

#include <vector>
#include <optional>
#include <stdint.h>

namespace minibinder {

class CommandBuffer {
  public:
    CommandBuffer(uint32_t size) : size(size), buffer(size) {
    }

    std::optional<uint32_t> readCommand() {
        uint32_t cmd;
        if (read(&cmd, sizeof(cmd)) != sizeof(cmd))
            return std::nullopt;
        return cmd;
    }
    uint32_t read(void *dest, uint32_t size);

    bool writeCommand(uint32_t cmd) {
        return write(&cmd, sizeof(cmd));
    }
    bool write(const void *src, uint32_t size);

    bool setBuffer(const void *src, uint32_t size);
    void *getBuffer() {
        return &buffer[0];
    }
    void clear() {
        pos = 0;
        end = 0;
    }
    bool setBytesLeft(uint32_t left) {
        if (left > size - pos)
            return false;
        end = pos + left;
        return true;
    }

    bool canRead(uint32_t size = 1) const {
        return pos + size <= end;
    }
    bool canWrite(uint32_t size = 1) const {
        return size <= this->size - pos;
    }
    uint32_t getSize() const {
        return size;
    }
    uint32_t bytesLeft() const {
        return end - pos;
    }

  private:
    uint32_t size;
    uint32_t pos = 0, end = 0;
    std::vector<char> buffer;
};

} // namespace minibinder
#endif
