#include "CommandBuffer.h"

#include <string.h>

using namespace minibinder;

uint32_t CommandBuffer::read(void *dest, uint32_t size) {
    if (!canRead(size))
        return 0;
    memcpy(dest, &buffer[pos], size);
    pos += size;
    return size;
}

bool CommandBuffer::write(const void *src, uint32_t size) {
    if (!canWrite(size))
        return false;
    memcpy(&buffer[pos], src, size);
    end += size;
    return true;
}

bool CommandBuffer::setBuffer(const void *src, uint32_t size) {
    if (size > this->size)
        return false;
    memcpy(&buffer[0], src, size);
    pos = 0;
    end = size;
    return true;
}
