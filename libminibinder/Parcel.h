#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_
#include <stdint.h>
#include <stdlib.h>

namespace minibinder {

class Parcel {
  public:
    void *getBuffer() const {
        return buffer;
    }
    size_t getSize() const {
        return size;
    }
    uint32_t *getOffsets() const {
        return offsets;
    }
    size_t getOffsetsSize() const {
        return offsetsSize;
    }

  private:
    void *buffer;
    size_t size;
    uint32_t *offsets;
    size_t offsetsSize;
};

}; // namespace minibinder

#endif
