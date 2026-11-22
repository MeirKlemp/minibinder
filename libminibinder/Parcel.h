#ifndef LIBMINIBINDER_PARCEL_H_
#define LIBMINIBINDER_PARCEL_H_

#include "Binder.h"

#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace minibinder {

class Parcel : std::enable_shared_from_this<Parcel> {
  public:
    class Builder;
    class Reader;

    static Builder builder() {
        return Builder();
    }
    Reader reader() {
        return Reader(shared_from_this());
    }
    static std::shared_ptr<Parcel> fromIPC(void *buffer, uint32_t size,
                                           uint32_t *offsets, uint32_t offsetsSize);

    class DataHolder {
      public:
        virtual const char *getBuffer() const = 0;
        virtual uint32_t getSize() const = 0;
        virtual const uint32_t *getOffsets() const = 0;
        virtual uint32_t getOffsetsSize() const = 0;
    };

    explicit Parcel(std::unique_ptr<DataHolder> data) : mData(std::move(data)) {};

    const char *getBuffer() const {
        return mData->getBuffer();
    }
    uint32_t getSize() const {
        return mData->getSize();
    }
    const uint32_t *getOffsets() const {
        return mData->getOffsets();
    }
    uint32_t getOffsetsSize() const {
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
        void alignBuffer(uint32_t alignment) {
            if (alignment > 1) {
                uint32_t padSize = alignment - mData->mBuffer.size() % alignment;
                mData->mBuffer.insert(mData->mBuffer.end(), padSize, '\0');
            }
        }

      public:
        template <std::integral T> Builder &write(T value) {
            alignBuffer(sizeof(T));
            auto v = reinterpret_cast<const char *>(value);
            mData->mBuffer.insert(mData->mBuffer.end(), v, v + sizeof(T));
            return *this;
        }

        Builder &write(const void *data, uint32_t size, uint32_t alignment = 1) {
            write(size);
            alignBuffer(alignment);
            auto d = reinterpret_cast<const char *>(data);
            mData->mBuffer.insert(mData->mBuffer.end(), d, d + size);
            return *this;
        }
        template <std::integral T> Builder &write(const T *data, uint32_t size) {
            return write(reinterpret_cast<const void *>(data), size, sizeof(T));
        }
        template <std::ranges::contiguous_range R>
            requires std::integral<std::ranges::range_value_t<R>>
        Builder &write(const R &r) {
            return write(std::ranges::data(r),
                         static_cast<uint32_t>(std::ranges::size(r)),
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
            uint32_t getSize() const override {
                return static_cast<uint32_t>(mBuffer.size());
            }
            const uint32_t *getOffsets() const override {
                return std::ranges::data(mOffsets);
            }
            uint32_t getOffsetsSize() const override {
                return static_cast<uint32_t>(mOffsets.size());
            }

            std::vector<char> mBuffer;
            std::vector<uint32_t> mOffsets;
        };

      private:
        std::unique_ptr<DataHolder> mData;
    };

  private:
    class IpcDataHolder : public DataHolder {
      public:
        const char *getBuffer() const override {
            return mBuffer;
        }
        uint32_t getSize() const override {
            return mSize;
        }
        const uint32_t *getOffsets() const override {
            return mOffsets;
        }
        uint32_t getOffsetsSize() const override {
            return mOffsetsSize;
        }
        IpcDataHolder(const void *buffer, uint32_t size, const uint32_t *offsets,
                      uint32_t offsetsSize)
            : mBuffer(reinterpret_cast<const char *>(buffer)), mSize(size),
              mOffsets(offsets), mOffsetsSize(offsetsSize) {
        }
        ~IpcDataHolder();

      private:
        const char *mBuffer;
        uint32_t mSize;
        const uint32_t *mOffsets;
        uint32_t mOffsetsSize;
    };

  public:
    class Reader {
      public:
        Reader(std::shared_ptr<Parcel> parcel) : mParcel(parcel) {
        }

        void setPosAt(size_t pos) {
            mPos = pos;
        }

      private:
        void alignPos(uint32_t alignment) {
            if (alignment > 1) {
                uint32_t padSize = alignment - mPos % alignment;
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
            memcpy(&result, mParcel->getBuffer() + mPos, sizeof(T));
            mPos += sizeof(T);
            return result;
        }
        template <class T = bool> std::optional<T> read() {
            auto optBool = read<uint8_t>();
            if (!optBool)
                return std::nullopt;
            if (optBool.value() > 1)
                return std::nullopt;
            return optBool.value();
        }
        std::optional<uint32_t> read(void *buffer, uint32_t capacity,
                                     uint32_t alignment = 1) {
            auto optSize = read<uint32_t>();
            if (!optSize)
                return std::nullopt;

            uint32_t size = optSize.value();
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
        std::optional<uint32_t> read(T *buffer, uint32_t capacity) {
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
        std::shared_ptr<Parcel> mParcel;
        size_t mPos = 0;
    };
};

}; // namespace minibinder

#endif
