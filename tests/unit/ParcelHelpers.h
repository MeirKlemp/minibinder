#ifndef MINIBINDER_TESTS_PARCEL_HELPERS_H_
#define MINIBINDER_TESTS_PARCEL_HELPERS_H_

#include "FakeDriver.h"

#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>

#include <uapi/minibinder.h>

#include <gtest/gtest.h>

#include <cerrno>
#include <cstring>
#include <memory>
#include <vector>

class LocalBinder : public minibinder::Binder {
  public:
    std::unique_ptr<minibinder::Parcel>
    transact(std::uint32_t, std::unique_ptr<minibinder::Parcel>,
             std::uint32_t) override {
        return nullptr;
    }
};

inline std::shared_ptr<minibinder::Binder> newBinder() {
    return minibinder::Binder::create<LocalBinder>();
}

// How often the free callback ran, and with what the last time.
inline int gFrees = 0;
inline const std::uint8_t *gFreed = nullptr;

// Really frees, so that ASan finds a parcel that still uses the buffer.
inline void freeData(const std::uint8_t *data) {
    gFrees++;
    gFreed = data;
    delete[] data;
}

// A parcel that borrows a buffer with these bytes and offsets, as if it was
// received.
inline minibinder::Parcel borrow(const void *data, std::uint32_t size,
                                 const std::uint32_t *offsets = nullptr,
                                 std::uint32_t nrOffsets = 0) {
    std::uint32_t offsetsAt = (size + 3) / 4 * 4;
    auto *buffer =
        new std::uint8_t[offsetsAt + nrOffsets * sizeof(std::uint32_t) + 1]();
    if (size)
        std::memcpy(buffer, data, size);
    auto *copy = reinterpret_cast<std::uint32_t *>(buffer + offsetsAt);
    if (nrOffsets)
        std::memcpy(copy, offsets, nrOffsets * sizeof(std::uint32_t));
    return minibinder::Parcel(buffer, size, copy, nrOffsets, freeData);
}

inline minibinder::Parcel borrow(const minibinder::Parcel &parcel) {
    return borrow(parcel.data(), parcel.size(), parcel.offsets(),
                  parcel.offsetsSize());
}

inline minibinder::Parcel borrowWords(const std::vector<std::uint32_t> &words) {
    return borrow(words.data(), words.size() * sizeof(std::uint32_t));
}

inline std::vector<std::uint8_t> bytesOf(const minibinder::Parcel &parcel) {
    return { parcel.data(), parcel.data() + parcel.size() };
}

inline std::vector<std::uint32_t> offsetsOf(const minibinder::Parcel &parcel) {
    return { parcel.offsets(), parcel.offsets() + parcel.offsetsSize() };
}

// What the driver requires of the offsets.
inline void expectValidOffsets(const minibinder::Parcel &parcel) {
    std::uint32_t end = 0;
    for (std::uint32_t offset : offsetsOf(parcel)) {
        EXPECT_EQ(offset % MINIB_OBJECT_REF_ALIGNMENT, 0u);
        EXPECT_GE(offset, end);
        end = offset + sizeof(minib_object_ref);
        EXPECT_LE(end, parcel.size());
    }
}

#endif
