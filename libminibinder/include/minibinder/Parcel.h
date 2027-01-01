#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_

#include <minibinder/Export.h>

#include <concepts>
#include <cstdint>
#include <cstring>
#include <climits>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace minibinder {

class Binder;

// A container that Parcel::readRange can fill, such as std::vector or std::string.
template <class R>
concept ReadableRange =
    std::ranges::range<R> && std::default_initializable<R> &&
    requires(R r, std::ranges::range_value_t<R> val, std::size_t size) {
        r.clear();
        r.resize(size);
        r.push_back(std::move(val));
    };

// A parcel keeps the binders in it alive: through the driver's buffer while it is
// borrowed, and by holding them itself once it owns its data.
//
// A parcel that was moved from is empty and can be used again.
class MINIB_API Parcel final {
  public:
    using FreeDataBuffer = void(const std::uint8_t *data);

    // Borrows the data, and calls freeDataBuffer when it's done with it, unless
    // that's null. Throws std::invalid_argument if size isn't a multiple of 4.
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

    // These throw std::invalid_argument, and change nothing, if the new position or
    // size isn't a multiple of 4, or the position is greater than the size.
    void setDataPosition(std::uint32_t pos);
    // Drops the binders past the new size, or grows the capacity if needed. What is
    // past the old capacity is zero.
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
    // Throws std::invalid_argument, and writes nothing, if binder is null.
    void writeBinder(std::shared_ptr<Binder> binder);
    std::uint8_t *writeInplace(std::uint32_t size);

    // The same as the method above for a type of that size.
    template <std::integral T> void writeIntegral(T num) {
        static_assert(sizeof(T) <= sizeof(std::uint64_t));
        if constexpr (std::same_as<T, bool>)
            writeBoolean(num);
        else if constexpr (sizeof(T) == sizeof(std::uint8_t))
            writeUint8(static_cast<std::uint8_t>(num));
        else if constexpr (sizeof(T) == sizeof(std::uint16_t))
            writeUint16(static_cast<std::uint16_t>(num));
        else if constexpr (sizeof(T) == sizeof(std::uint32_t))
            writeUint32(static_cast<std::uint32_t>(num));
        else
            writeUint64(static_cast<std::uint64_t>(num));
    }

    // Same as writeRange of the characters.
    void writeString(std::string_view str);

    // Write the number of elements and then the elements: integers and booleans are
    // packed, anything else is written one after the other.
    template <std::ranges::sized_range R> void writeRange(const R &r) {
        using V = std::ranges::range_value_t<R>;
        std::size_t count = std::ranges::size(r);

        if (!count) {
            writeUint32(count);
            return;
        }

        if constexpr (std::integral<V>) {
            if (count > MAX_SIZE / sizeof(V))
                throw std::length_error("Parcel range is too big");
            writeUint32(count);
            std::uint8_t *cursor = writeInplace(count * sizeof(V));
            if constexpr (std::ranges::contiguous_range<const R>) {
                std::memcpy(cursor, std::ranges::data(r), count * sizeof(V));
            } else {
                for (V val : r) {
                    std::memcpy(cursor, &val, sizeof(V));
                    cursor += sizeof(V);
                }
            }
        } else {
            if (count > MAX_SIZE / ALIGNMENT)
                throw std::length_error("Parcel range is too big");
            writeUint32(count);
            for (const V &val : r)
                writeElement(val);
        }
    }

    // A literal would be written with its NUL, use writeString.
    template <std::size_t N> void writeRange(const char (&)[N]) = delete;

    // A read that fails returns nothing and doesn't change the position.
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
    // Fails for a size of 0.
    const std::uint8_t *readInplace(std::uint32_t size);

    template <std::integral T> std::optional<T> readIntegral() {
        static_assert(sizeof(T) <= sizeof(std::uint64_t));
        auto cast = [](auto num) {
            return num ? std::optional(static_cast<T>(*num)) : std::nullopt;
        };
        if constexpr (std::same_as<T, bool>)
            return readBoolean();
        else if constexpr (sizeof(T) == sizeof(std::uint8_t))
            return cast(readUint8());
        else if constexpr (sizeof(T) == sizeof(std::uint16_t))
            return cast(readUint16());
        else if constexpr (sizeof(T) == sizeof(std::uint32_t))
            return cast(readUint32());
        else
            return cast(readUint64());
    }

    std::optional<std::string> readString();

    // Read what writeRange wrote, replacing the content of r. Fails if any of the
    // elements does, in which case the position doesn't change and the content of r
    // is unspecified.
    template <ReadableRange R> bool readRangeInplace(R &r) {
        std::uint32_t saved = mDataPos;
        if (readElements(r))
            return true;
        mDataPos = saved;
        return false;
    }

    template <ReadableRange R> std::optional<R> readRange() {
        R result;
        if (!readRangeInplace(result))
            return std::nullopt;
        return result;
    }

    // Implement these for your class. To be used in ranges, it must write
    // something.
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
    // Adds binders at these offsets from start. The offsets must be sorted, and no
    // other binder may be between them.
    void insertBinders(std::uint32_t start, std::span<const std::uint32_t> offsets,
                       std::span<const std::shared_ptr<Binder>> binders);
    // Drop binders between [start, end).
    void dropBindersBetween(std::uint32_t start, std::uint32_t end);

    template <class V> void writeElement(const V &val) {
        if constexpr (std::convertible_to<V, std::shared_ptr<Binder>>) {
            writeBinder(val);
        } else if constexpr (std::ranges::range<V>) {
            writeRange(val);
        } else {
            static_assert(std::is_class_v<V>, "Unsupported range element");
            writeParcelable(val);
        }
    }

    template <class V> std::optional<V> readElement() {
        if constexpr (std::same_as<V, std::shared_ptr<Binder>>) {
            auto binder = readBinder();
            return binder ? std::optional(std::move(binder)) : std::nullopt;
        } else if constexpr (std::ranges::range<V>) {
            return readRange<V>();
        } else {
            static_assert(std::is_class_v<V>, "Unsupported range element");
            return readParcelable<V>();
        }
    }

    template <class R> bool readElements(R &r) {
        using V = std::ranges::range_value_t<R>;
        // The least an element can take, to not trust the count of the sender.
        constexpr std::size_t MIN_SIZE = std::integral<V> ? sizeof(V) : ALIGNMENT;

        r.clear();
        auto count = readUint32();
        if (!count || *count > dataAvailable() / MIN_SIZE)
            return false;
        if (*count == 0)
            return true;

        if constexpr (std::integral<V>) {
            const std::uint8_t *cursor = readInplace(*count * sizeof(V));
            if constexpr (std::same_as<V, bool>) {
                for (std::uint32_t i = 0; i < *count; i++)
                    r.push_back(cursor[i] != 0);
            } else {
                r.resize(*count);
                if constexpr (std::ranges::contiguous_range<R>) {
                    std::memcpy(std::ranges::data(r), cursor, *count * sizeof(V));
                } else {
                    for (V &val : r) {
                        std::memcpy(&val, cursor, sizeof(V));
                        cursor += sizeof(V);
                    }
                }
            }
        } else {
            for (std::uint32_t i = 0; i < *count; i++) {
                auto val = readElement<V>();
                if (!val)
                    return false;
                r.push_back(std::move(*val));
            }
        }
        return true;
    }

    template <class T> void writeRaw(const T &val);
    template <class T> std::optional<T> readRaw();

    std::vector<uint8_t> mData;
    // Sorted. mBinders[i] is the binder at mOffsets[i].
    std::vector<uint32_t> mOffsets;
    std::vector<std::shared_ptr<Binder>> mBinders;
    Borrowed mBorrowed;

    std::uint32_t mSize = 0;
    std::uint32_t mDataPos = 0;
    std::int32_t mError = 0;
};

// The data, binders and error of parcel. It is read back with its position at 0.
template <> void Parcel::writeParcelable(const Parcel &parcel);
template <> std::optional<Parcel> Parcel::readParcelable();

}; // namespace minibinder

#endif
