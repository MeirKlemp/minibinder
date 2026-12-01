#ifndef LIBMINIBINDER_COMMAND_BUFFER_H_
#define LIBMINIBINDER_COMMAND_BUFFER_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

namespace minibinder {

class MINIB_API CommandBuffer {
  public:
    CommandBuffer(std::uint32_t capacity) : mCapacity(capacity), mBuffer(capacity) {
    }

    std::optional<std::uint32_t> readCommand() {
        std::uint32_t cmd;
        if (read(&cmd, sizeof(cmd)) != sizeof(cmd))
            return std::nullopt;
        return cmd;
    }
    std::uint32_t read(void *dest, std::uint32_t size);

    bool writeCommand(std::uint32_t cmd) {
        return write(&cmd, sizeof(cmd));
    }
    bool write(const void *src, std::uint32_t size);

    bool setBuffer(const void *src, std::uint32_t size);
    void *getBuffer() {
        return &mBuffer[0];
    }
    void setPosition(std::uint32_t pos) {
        mPos = std::min(pos, mCapacity);
        mEnd = std::max(mPos, mEnd);
    }
    void setEndPosition(std::uint32_t end) {
        mEnd = std::min(end, mCapacity);
        mPos = std::min(mPos, mEnd);
    }

    bool canRead(std::uint32_t size = 1) const {
        return size <= mEnd - mPos;
    }
    bool canWrite(std::uint32_t size = 1) const {
        return size <= mCapacity - mEnd;
    }
    std::uint32_t getCapacity() const {
        return mCapacity;
    }
    std::uint32_t getSize() const {
        return mEnd - mPos;
    }

    friend std::ostream &operator<<(std::ostream &os, const CommandBuffer &buffer);

  private:
    std::uint32_t mCapacity;
    std::uint32_t mPos = 0, mEnd = 0;
    std::vector<char> mBuffer;
};

} // namespace minibinder
#endif
