#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_

#include <minibinder/Export.h>
#include <minibinder/Binder.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <ranges>
#include <optional>
#include <type_traits>
#include <vector>

namespace minibinder {

class MINIB_API Parcel : public std::enable_shared_from_this<Parcel> {
  public:
    class Builder;
    class Reader;

    static Builder builder() {
        return Builder();
    }
    Reader reader() const {
        return Reader(shared_from_this());
    }
    static std::shared_ptr<Parcel> fromIPC(void *buffer, std::uint32_t size,
                                           std::uint32_t *offsets,
                                           std::uint32_t offsetsSize);

    class DataHolder {
      public:
        virtual const char *getBuffer() const = 0;
        virtual std::uint32_t getSize() const = 0;
        virtual const std::uint32_t *getOffsets() const = 0;
        virtual std::uint32_t getOffsetsSize() const = 0;
    };

    explicit Parcel(std::unique_ptr<DataHolder> data) : mData(std::move(data)) {};

    const char *getBuffer() const {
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

  private:
    std::unique_ptr<DataHolder> mData;

  public:
    class Builder {
      public:
        // Can be called only once.
        std::shared_ptr<Parcel> build();

      private:
        void alignBuffer(std::uint32_t alignment) {
            if (alignment > 1) {
                std::uint32_t padSize =
                    alignment - mData->mBuffer.size() % alignment;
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

        Builder &write(const void *data, std::uint32_t size,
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
            return write(std::ranges::data(r),
                         static_cast<std::uint32_t>(std::ranges::size(r)),
                         sizeof(std::ranges::range_value_t<R>));
        }
        Builder &write(Binder::Ref ref);
        // TODO add template: push range of binder refs.

      private:
        class DataHolder : public Parcel::DataHolder {
          public:
            const char *getBuffer() const override {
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

            std::vector<char> mBuffer;
            std::vector<std::uint32_t> mOffsets;
        };

      private:
        std::unique_ptr<DataHolder> mData = std::make_unique<DataHolder>();
    };

  private:
    class IpcDataHolder : public DataHolder {
      public:
        const char *getBuffer() const override {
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
            : mBuffer(reinterpret_cast<const char *>(buffer)), mSize(size),
              mOffsets(offsets), mOffsetsSize(offsetsSize) {
        }
        ~IpcDataHolder();

      private:
        const char *mBuffer;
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
        void alignPos(std::uint32_t alignment) {
            if (alignment > 1) {
                std::uint32_t padSize = alignment - mPos % alignment;
                if (padSize <= mParcel->getSize() - mPos)
                    mPos += padSize;
            }
        }

      public:
        template <std::integral T> std::optional<T> read() {
            T result;
            alignPos(sizeof(T));
            if (sizeof(T) > mParcel->getSize() - mPos)
                return std::nullopt;
            std::memcpy(&result, mParcel->getBuffer() + mPos, sizeof(T));
            mPos += sizeof(T);
            return result;
        }
        template <class T = bool> std::optional<T> read() {
            auto optBool = read<std::uint8_t>();
            if (!optBool)
                return std::nullopt;
            if (optBool.value() > 1)
                return std::nullopt;
            return optBool.value();
        }
        std::optional<std::uint32_t> read(void *buffer, std::uint32_t capacity,
                                          std::uint32_t alignment = 1) {
            auto optSize = read<std::uint32_t>();
            if (!optSize)
                return std::nullopt;

            std::uint32_t size = optSize.value();
            if (size > capacity)
                return std::nullopt;

            alignPos(alignment);
            if (size > mParcel->getSize() - mPos)
                return std::nullopt;

            memcpy(buffer, mParcel->getBuffer() + mPos, size);
            mPos += size;
            return size;
        }
        template <std::integral T>
        std::optional<std::uint32_t> read(T *buffer, std::uint32_t capacity) {
            return read(reinterpret_cast<void *>(buffer), capacity, sizeof(T));
        }
        template <std::ranges::contiguous_range R>
            requires std::integral<std::ranges::range_value_t<R>>
        std::optional<R> read() {
            R result;
            auto size = read(std::ranges::data(result),
                             sizeof(std::ranges::range_value_t<R>));
            if (size)
                return result;
            return std::nullopt;
        }
        std::optional<Binder::Ref> read();

      private:
        std::shared_ptr<const Parcel> mParcel;
        std::size_t mPos = 0;
    };
};

}; // namespace minibinder

#endif
