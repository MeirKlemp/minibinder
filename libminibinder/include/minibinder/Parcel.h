#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_

#include <minibinder/Export.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <ranges>
#include <optional>
#include <type_traits>
#include <vector>

namespace minibinder {

class Binder;
class BinderRef;

class MINIB_API Parcel final : public std::enable_shared_from_this<Parcel> {
  public:
    class Builder;
    class Reader;

    static Builder builder() {
        return Builder();
    }
    Reader reader() const {
        return Reader(shared_from_this());
    }
    static std::shared_ptr<Parcel> fromIPC(const void *buffer, std::uint32_t size,
                                           const std::uint32_t *offsets,
                                           std::uint32_t offsetsSize);

    class DataHolder {
      public:
        virtual const std::uint8_t *getBuffer() const = 0;
        virtual std::uint32_t getSize() const = 0;
        virtual const std::uint32_t *getOffsets() const = 0;
        virtual std::uint32_t getOffsetsSize() const = 0;
        virtual ~DataHolder() {
        }
    };

    explicit Parcel(std::unique_ptr<DataHolder> data) : mData(std::move(data)) {};

    const std::uint8_t *getBuffer() const {
        return mData->getBuffer();
    }
    std::uint32_t getSize() const {
        return mData->getSize();
    }
    const std::uint32_t *getOffsets() const {
        return mData->getOffsets();
    }
    std::uint32_t getOffsetsSize() const {
        return mData->getOffsetsSize();
    }

    Parcel(const Parcel &) = delete;
    Parcel operator=(const Parcel &) = delete;
    Parcel(Parcel &&) = delete;
    Parcel operator=(Parcel &&) = delete;

    friend std::ostream &operator<<(std::ostream &os, const Parcel &parcel);

  private:
    std::unique_ptr<DataHolder> mData;

  public:
    class Builder {
      public:
        // Can be called only once.
        std::shared_ptr<Parcel> build();

      private:
        static std::size_t alignUp(std::size_t pos, std::size_t alignment) {
            return (pos + alignment - 1) / alignment * alignment;
        }

        void alignBuffer(std::uint32_t alignment) {
            if (alignment > 1) {
                std::uint32_t padSize = alignUp(mData->mBuffer.size(), alignment) -
                                        mData->mBuffer.size();
                mData->mBuffer.insert(mData->mBuffer.end(), padSize, '\0');
            }
        }

      public:
        template <std::integral T> Builder &write(T value) {
            alignBuffer(sizeof(T));
            auto v = reinterpret_cast<const char *>(&value);
            mData->mBuffer.insert(mData->mBuffer.end(), v, v + sizeof(T));
            return *this;
        }

        template <class T>
            requires std::is_same_v<void, T>
        Builder &write(const T *data, std::uint32_t size,
                       std::uint32_t alignment = 1) {
            write(size);
            alignBuffer(alignment);
            auto d = reinterpret_cast<const char *>(data);
            mData->mBuffer.insert(mData->mBuffer.end(), d, d + size);
            return *this;
        }

        template <std::integral T>
        Builder &write(const T *data, std::uint32_t size) {
            return write(reinterpret_cast<const void *>(data), size, sizeof(T));
        }

        template <std::ranges::contiguous_range R>
            requires std::integral<std::ranges::range_value_t<R>>
        Builder &write(const R &r) {
            return write(reinterpret_cast<const void *>(std::ranges::data(r)),
                         static_cast<std::uint32_t>(std::ranges::size(r)),
                         sizeof(std::ranges::range_value_t<R>));
        }

        template <std::same_as<BinderRef> T> Builder &write(T ref);

        template <std::derived_from<Binder> T>
        Builder &write(std::shared_ptr<T> binder) {
            return write(binder->getRef());
        }

        template <std::ranges::contiguous_range R>
            requires std::is_same_v<BinderRef, std::ranges::range_value_t<R>> ||
                     std::is_same_v<std::shared_ptr<Binder>,
                                    std::ranges::range_value_t<R>>
        Builder &write(const R &r) {
            write(static_cast<std::uint32_t>(std::ranges::size(r)));
            for (auto ref : r) {
                write(ref);
            }
            return *this;
        }

      private:
        class DataHolder : public Parcel::DataHolder {
          public:
            const std::uint8_t *getBuffer() const override {
                return std::ranges::data(mBuffer);
            }
            std::uint32_t getSize() const override {
                return static_cast<std::uint32_t>(mBuffer.size());
            }
            const std::uint32_t *getOffsets() const override {
                return std::ranges::data(mOffsets);
            }
            std::uint32_t getOffsetsSize() const override {
                return static_cast<std::uint32_t>(mOffsets.size());
            }

            std::vector<std::uint8_t> mBuffer;
            std::vector<std::uint32_t> mOffsets;
            std::vector<std::shared_ptr<Binder>> mBinders;
        };

      private:
        std::unique_ptr<DataHolder> mData = std::make_unique<DataHolder>();
    };

  private:
    class IpcDataHolder : public DataHolder {
      public:
        const std::uint8_t *getBuffer() const override {
            return mBuffer;
        }
        std::uint32_t getSize() const override {
            return mSize;
        }
        const std::uint32_t *getOffsets() const override {
            return mOffsets;
        }
        std::uint32_t getOffsetsSize() const override {
            return mOffsetsSize;
        }
        IpcDataHolder(const void *buffer, std::uint32_t size,
                      const std::uint32_t *offsets, std::uint32_t offsetsSize)
            : mBuffer(static_cast<const std::uint8_t *>(buffer)), mSize(size),
              mOffsets(offsets), mOffsetsSize(offsetsSize) {
        }
        ~IpcDataHolder();

      private:
        const std::uint8_t *mBuffer;
        std::uint32_t mSize;
        const std::uint32_t *mOffsets;
        std::uint32_t mOffsetsSize;
    };

  public:
    class Reader {
      public:
        Reader(std::shared_ptr<const Parcel> parcel) : mParcel(parcel) {
        }

        void setPosAt(std::size_t pos) {
            mPos = pos;
        }

      private:
        static std::size_t alignUp(std::size_t pos, std::size_t alignment) {
            return (pos + alignment - 1) / alignment * alignment;
        }

        std::optional<std::size_t> locate(std::size_t n,
                                          std::size_t alignment) const {
            const std::size_t start = alignUp(mPos, alignment);
            const std::size_t total = mParcel->getSize();
            if (start > total || n > total - start)
                return std::nullopt;
            return start;
        }

      public:
        std::optional<std::uint32_t> peekArraySize() const {
            auto start = locate(sizeof(std::uint32_t), sizeof(std::uint32_t));
            if (!start)
                return std::nullopt;

            std::uint32_t result;
            std::memcpy(&result, mParcel->getBuffer() + *start,
                        sizeof(std::uint32_t));
            return result;
        }

        template <std::integral T> std::optional<T> read() {
            auto start = locate(sizeof(T), sizeof(T));
            if (!start)
                return std::nullopt;

            T result;
            if constexpr (std::is_same_v<T, bool>) {
                std::uint8_t byte;
                std::memcpy(&byte, mParcel->getBuffer() + *start, 1);
                result = (byte != 0);
            } else {
                std::memcpy(&result, mParcel->getBuffer() + *start, sizeof(T));
            }
            mPos = *start + sizeof(T);
            return result;
        }

        template <class T>
            requires std::is_same_v<void, T>
        std::optional<std::uint32_t> read(T *buffer, std::uint32_t capacity,
                                          std::uint32_t alignment = 1) {
            auto saved = mPos;

            auto size = read<uint32_t>();
            if (!size || *size > capacity) {
                mPos = saved;
                return std::nullopt;
            }

            auto start = locate(*size, alignment);
            if (!start) {
                mPos = saved;
                return std::nullopt;
            }

            if (*size)
                std::memcpy(buffer, mParcel->getBuffer() + *start, *size);
            mPos = *start + *size;
            return *size;
        }

        template <std::integral T>
        std::optional<std::uint32_t> read(T *buffer, std::uint32_t maxCount) {
            auto bytes =
                read(static_cast<void *>(buffer), maxCount * sizeof(T), sizeof(T));
            if (!bytes)
                return std::nullopt;
            return *bytes / sizeof(T);
        }

        template <std::ranges::contiguous_range R>
            requires std::integral<std::ranges::range_value_t<R>>
        std::optional<R> read() {
            using V = std::ranges::range_value_t<R>;

            auto saved = mPos;

            auto bytes = read<uint32_t>();
            if (!bytes || *bytes % sizeof(V) != 0) {
                mPos = saved;
                return std::nullopt;
            }

            auto start = locate(*bytes, sizeof(V));
            if (!start) {
                mPos = saved;
                return std::nullopt;
            }

            if constexpr (requires { std::tuple_size<R>::value; }) {
                R result{};
                if (!read<V>(std::ranges::data(result), std::ranges::size(result)))
                    return std::nullopt;
                return result;
            } else {
                R result;
                result.resize(*bytes / sizeof(V));
                if (*bytes)
                    std::memcpy(std::ranges::data(result),
                                mParcel->getBuffer() + *start, *bytes);
                mPos = *start + *bytes;
                return result;
            }
        }

        template <std::same_as<BinderRef> T> std::optional<T> read();

        template <std::same_as<Binder> T> std::optional<std::shared_ptr<T>> read();

        // TODO: Read range of binder refs

      private:
        std::shared_ptr<const Parcel> mParcel;
        std::size_t mPos = 0;
    };
};

}; // namespace minibinder

#endif
