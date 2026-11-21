#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_

#include <functional>
#include <stdint.h>
#include <stdlib.h>

namespace minibinder {

class Parcel {
  public:
    Parcel(void *buffer, uint32_t size, uint32_t *offsets, uint32_t offsetsSize,
           std::function<void(void *)> freeBuffer)
        : buffer(buffer), size(size), offsets(offsets), offsetsSize(offsetsSize),
          freeBuffer(freeBuffer) {};
    ~Parcel() {
        freeBuffer(buffer);
    }

    void *getBuffer() const {
        return buffer;
    }
    uint32_t getSize() const {
        return size;
    }
    uint32_t *getOffsets() const {
        return offsets;
    }
    uint32_t getOffsetsSize() const {
        return offsetsSize;
    }

  private:
    void *buffer;
    uint32_t size;
    uint32_t *offsets;
    uint32_t offsetsSize;
    std::function<void(void *)> freeBuffer;
};

}; // namespace minibinder

#endif
