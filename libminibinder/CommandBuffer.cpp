#include <minibinder/CommandBuffer.h>

#include <cstring>
#include <format>

namespace minibinder {

std::uint32_t CommandBuffer::read(void *dest, std::uint32_t size) {
    if (!canRead(size))
        return 0;
    std::memcpy(dest, &mBuffer[mPos], size);
    mPos += size;
    return size;
}

bool CommandBuffer::write(const void *src, std::uint32_t size) {
    if (!canWrite(size))
        return false;
    std::memcpy(&mBuffer[mEnd], src, size);
    mEnd += size;
    return true;
}

bool CommandBuffer::setBuffer(const void *src, std::uint32_t size) {
    if (size > mCapacity)
        return false;
    std::memcpy(&mBuffer[0], src, size);
    mPos = 0;
    mEnd = size;
    return true;
}

std::ostream &operator<<(std::ostream &os, const CommandBuffer &buffer) {
    for (uint32_t i = buffer.mPos; i < buffer.mEnd; i++)
        os << std::format("{:02x} ", static_cast<unsigned char>(buffer.mBuffer[i]));
    return os;
}

} // namespace minibinder
