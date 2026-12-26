#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <cstring>
#include <climits>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <vector>

namespace minibinder {

class Binder;

// A parcel keeps the binders in it alive: through the driver's buffer while it is
// borrowed, and by holding them itself once it owns its data.
class MINIB_API Parcel final {
  public:
    using FreeDataBuffer = void(const std::uint8_t *data);

    explicit Parcel(const std::uint8_t *data, std::uint32_t size,
                    const std::uint32_t *offsets, std::uint32_t offsetsSize,
                    FreeDataBuffer *freeDataBuffer);
    explicit Parcel(std::uint32_t capacity = 0);

    Parcel(const Parcel &other);
    Parcel(Parcel &&other) noexcept;
    Parcel &operator=(Parcel other) noexcept;

    ~Parcel();

    const std::uint8_t *data() const;
    std::uint32_t size() const;
    std::uint32_t capacity() const;
    const std::uint32_t *offsets() const;
    std::uint32_t offsetsSize() const;
    std::uint32_t dataPosition() const;
    std::uint32_t dataAvailable() const;
    std::int32_t error() const;

    // New position must be less or equal to size.
    void setDataPosition(std::uint32_t pos);
    // New size must be less or equal to capacity. Drops the binders past it.
    void setSize(std::uint32_t size);
    void setError(std::int32_t error);
    void clearError();

    void writeBoolean(bool val);
    void writeInt8(std::int8_t num);
    void writeUint8(std::uint8_t num);
    void writeInt16(std::int16_t num);
    void writeUint16(std::uint16_t num);
    void writeInt32(std::int32_t num);
    void writeUint32(std::uint32_t num);
    void writeInt64(std::int64_t num);
    void writeUint64(std::uint64_t num);
    void writeBinder(std::shared_ptr<Binder> binder);
    std::uint8_t *writeInplace(std::uint32_t size);

    template <std::integral T> void writeIntegral(T num);

    template <std::ranges::contiguous_range R>
        requires std::integral<std::ranges::range_value_t<R>>
    void writeRange(const R &r) {
        using V = std::ranges::range_value_t<R>;
        auto size = static_cast<std::uint32_t>(std::ranges::size(r));
        auto bytes = size * sizeof(V);
        writeUint32(size);
        std::memcpy(writeInplace(bytes), std::ranges::data(r), bytes);
    }

    std::optional<bool> readBoolean();
    std::optional<std::int8_t> readInt8();
    std::optional<std::uint8_t> readUint8();
    std::optional<std::int16_t> readInt16();
    std::optional<std::uint16_t> readUint16();
    std::optional<std::int32_t> readInt32();
    std::optional<std::uint32_t> readUint32();
    std::optional<std::int64_t> readInt64();
    std::optional<std::uint64_t> readUint64();
    std::shared_ptr<Binder> readBinder();
    const std::uint8_t *readInplace(std::uint32_t size);

    template <std::integral T> std::optional<T> readIntegral();

    template <std::ranges::contiguous_range R>
        requires std::integral<std::ranges::range_value_t<R>> &&
                 requires(R r, std::size_t n) { r.resize(n); }
    bool readRangeInplace(R &r) {
        using V = std::ranges::range_value_t<R>;

        std::uint32_t saved = mDataPos;
        auto size = readUint32();
        if (!size) {
            mDataPos = saved;
            return false;
        }

        if (*size > dataAvailable() / sizeof(V)) {
            mDataPos = saved;
            return false;
        }

        r.resize(*size);
        std::uint32_t bytes = *size * sizeof(V);
        if (!bytes)
            return true;

        const std::uint8_t *cursor = readInplace(bytes);
        if (!cursor)
            return false;
        std::memcpy(std::ranges::data(r), cursor, bytes);
        return true;
    }

    template <std::ranges::contiguous_range R>
        requires std::integral<std::ranges::range_value_t<R>> &&
                 requires(R r, std::size_t n) { r.resize(n); }
    std::optional<R> readRange() {
        R result;
        if (!readRangeInplace(result))
            return std::nullopt;
        return result;
    }

    // Implement these for your class.
    template <class T> void writeParcelable(const T &parcelable);
    template <class T> std::optional<T> readParcelable();

    friend std::ostream &operator<<(std::ostream &os, const Parcel &parcel);

  private:
    static constexpr std::uint32_t ALIGNMENT = 4;
    static constexpr std::uint32_t MAX_SIZE = UINT_MAX * ALIGNMENT / ALIGNMENT;
    static std::uint32_t alignUp(std::uint32_t pos,
                                 std::uint32_t alignment = ALIGNMENT);

    struct Borrowed {
        std::span<const std::uint8_t> data;
        std::span<const std::uint32_t> offsets;
        FreeDataBuffer *free = nullptr;
    };

    bool isBorrowed() const;
    std::span<const std::uint8_t> dataSpan() const;
    std::span<const std::uint32_t> offsetsSpan() const;

    void ensureCapacity(std::uint32_t required);
    void makeOwned();
    void releaseBorrowed();
    void swap(Parcel &other) noexcept;

    std::vector<std::shared_ptr<Binder>> resolveBinders() const;
    // Drop binders between [start, end).
    void dropBindersBetween(std::uint32_t start, std::uint32_t end);

    template <class T> void writeRaw(const T &val);
    template <class T> std::optional<T> readRaw();

    std::vector<uint8_t> mData;
    std::vector<uint32_t> mOffsets;
    std::vector<std::shared_ptr<Binder>> mBinders;
    Borrowed mBorrowed;

    std::uint32_t mSize = 0;
    std::uint32_t mDataPos = 0;
    std::int32_t mError = 0;
};

}; // namespace minibinder

#endif
