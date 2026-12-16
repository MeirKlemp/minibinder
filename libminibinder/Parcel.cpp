#include <minibinder/Parcel.h>

#include <minibinder/Binder.h>
#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

#include <climits>
#include <format>
#include <stdexcept>

namespace minibinder {

static void freeHeapBuffer(const std::uint8_t *buffer) {
    if (buffer)
        delete[] buffer;
}

Parcel::Parcel(std::uint8_t *buffer, std::uint32_t size, std::uint32_t *offsets,
               std::uint32_t offsetsSize, FreeBuffer *freeBuffer, bool readOnly)
    : mBuffer(buffer), mSize(size), mCapacity(size), mOffsets(offsets),
      mOffsetsSize(offsetsSize), mOffsetsCapacity(offsetsSize), mDataPos(0),
      mFreeBuffer(freeBuffer), mReadOnly(readOnly) {
    if (size % ALIGNMENT != 0)
        throw std::runtime_error("Parcel buffer not aligned");
}

Parcel::Parcel(std::uint32_t capacity)
    : Parcel(nullptr, 0, nullptr, 0, nullptr, false) {
    if (capacity)
        allocate(capacity);
}

Parcel::Parcel(const Parcel &other) {
    uint8_t *buffer = new uint8_t[other.capacity()];
    std::memcpy(buffer, other.buffer(), other.size());
    uint32_t *offsets = new uint32_t[other.mOffsetsCapacity];
    std::memcpy(buffer, other.offsets(),
                other.offsetsSize() * sizeof(std::uint32_t));
    mBuffer = buffer;
    mSize = other.size();
    mCapacity = other.capacity();
    mOffsets = offsets;
    mOffsetsSize = other.offsetsSize();
    mOffsetsCapacity = other.mOffsetsCapacity;
    mFreeBuffer = freeHeapBuffer;
    mDataPos = other.dataPosition();
    mReadOnly = false;
}

Parcel::Parcel(Parcel &&other)
    : mBuffer(other.mBuffer), mSize(other.size()), mCapacity(other.capacity()),
      mOffsets(other.mOffsets), mOffsetsSize(other.offsetsSize()),
      mOffsetsCapacity(other.mOffsetsCapacity), mDataPos(other.dataPosition()),
      mFreeBuffer(other.mFreeBuffer), mReadOnly(other.mReadOnly) {
    other.mFreeBuffer = nullptr;
}

Parcel &Parcel::operator=(const Parcel &other) {
    if (mFreeBuffer && mBuffer)
        mFreeBuffer(mBuffer);

    uint8_t *buffer = mBuffer;
    uint32_t capacity = mCapacity;
    if (capacity < other.size()) {
        capacity = other.capacity();
        buffer = new uint8_t[capacity];
    }
    std::memcpy(buffer, other.buffer(), other.size());

    uint32_t *offsets = mOffsets;
    uint32_t offsetsCapacity = mOffsetsCapacity;
    if (offsetsCapacity < other.offsetsSize()) {
        offsetsCapacity = other.mOffsetsCapacity;
        offsets = new uint32_t[offsetsCapacity];
    }
    std::memcpy(buffer, other.offsets(),
                other.offsetsSize() * sizeof(std::uint32_t));

    mBuffer = buffer;
    mSize = other.size();
    mCapacity = capacity;
    mOffsets = offsets;
    mOffsetsSize = other.offsetsSize();
    mOffsetsCapacity = offsetsCapacity;
    mFreeBuffer = freeHeapBuffer;
    mDataPos = other.dataPosition();
    mReadOnly = false;

    return *this;
}

Parcel &Parcel::operator=(Parcel &&other) {
    if (mFreeBuffer && mBuffer)
        mFreeBuffer(mBuffer);

    mBuffer = other.mBuffer;
    mSize = other.size();
    mCapacity = other.capacity();
    mOffsets = other.mOffsets;
    mOffsetsSize = other.offsetsSize();
    mOffsetsCapacity = other.mOffsetsCapacity;
    mFreeBuffer = other.mFreeBuffer;
    mDataPos = other.dataPosition();
    mReadOnly = other.mReadOnly;

    other.mFreeBuffer = nullptr;

    return *this;
}

Parcel::~Parcel() {
    if (mFreeBuffer && mBuffer)
        mFreeBuffer(mBuffer);
}

const std::uint8_t *Parcel::buffer() const {
    return mBuffer;
}

std::uint32_t Parcel::size() const {
    return mSize;
}

std::uint32_t Parcel::capacity() const {
    return mCapacity;
}

const std::uint32_t *Parcel::offsets() const {
    return mOffsets;
}

std::uint32_t Parcel::offsetsSize() const {
    return mOffsetsSize;
}

std::uint32_t Parcel::dataPosition() const {
    return mDataPos;
}

std::uint32_t Parcel::dataAvailable() const {
    return mSize - mDataPos;
}

void Parcel::setDataPosition(std::uint32_t pos) {
    if (pos > mSize)
        throw std::invalid_argument("setDataPosition: pos greater than size");
    mDataPos = pos;
}

void Parcel::setSize(std::uint32_t size) {
    if (size > mCapacity)
        throw std::invalid_argument("setSize: size greater than capacity");
    mSize = size;
}

void Parcel::writeBoolean(bool val) {
    std::memcpy(writeInplace(sizeof(val)), &val, sizeof(val));
}

void Parcel::writeInt8(std::int8_t num) {
    std::memcpy(writeInplace(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeUint8(std::uint8_t num) {
    std::memcpy(writeInplace(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeInt16(std::int16_t num) {
    std::memcpy(writeInplace(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeUint16(std::uint16_t num) {
    std::memcpy(writeInplace(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeInt32(std::int32_t num) {
    std::memcpy(writeCursor(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeUint32(std::uint32_t num) {
    std::memcpy(writeCursor(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeInt64(std::int64_t num) {
    std::memcpy(writeCursor(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeUint64(std::uint64_t num) {
    std::memcpy(writeCursor(sizeof(num)), &num, sizeof(num));
}

void Parcel::writeBinderRef(BinderRef ref) {
    struct minib_object_ref src{ ref.ref, ref.type, 0 };
    std::uint32_t offset = mDataPos;
    std::memcpy(writeCursor(sizeof(src)), &src, sizeof(src));
    allocateOffset();
    mOffsets[mOffsetsSize++] = offset;
}

void Parcel::writeBinder(std::shared_ptr<Binder> binder) {
    writeBinderRef(binder->ref());
}

std::uint8_t *Parcel::writeInplace(std::uint32_t size) {
    std::uint8_t *cursor = writeCursor(size);
    std::uint32_t end = alignUp(mDataPos + size);
    std::memset(cursor, 0, end - mDataPos);
    return cursor;
}

template <> void Parcel::writeIntegral(bool val) {
    writeBoolean(val);
}

template <> void Parcel::writeIntegral(std::int8_t num) {
    writeInt8(num);
}

template <> void Parcel::writeIntegral(std::uint8_t num) {
    writeUint8(num);
}

template <> void Parcel::writeIntegral(std::int16_t num) {
    writeInt16(num);
}

template <> void Parcel::writeIntegral(std::uint16_t num) {
    writeUint16(num);
}

template <> void Parcel::writeIntegral(std::int32_t num) {
    writeInt32(num);
}

template <> void Parcel::writeIntegral(std::uint32_t num) {
    writeUint32(num);
}

template <> void Parcel::writeIntegral(std::int64_t num) {
    writeInt64(num);
}

template <> void Parcel::writeIntegral(std::uint64_t num) {
    writeUint64(num);
}

std::optional<bool> Parcel::readBoolean() {
    const std::uint8_t *cursor = readInplace(sizeof(bool));
    if (!cursor)
        return std::nullopt;
    return *cursor;
}

std::optional<std::int8_t> Parcel::readInt8() {
    std::int8_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::uint8_t> Parcel::readUint8() {
    std::uint8_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::int16_t> Parcel::readInt16() {
    std::int16_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::uint16_t> Parcel::readUint16() {
    std::uint16_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::int32_t> Parcel::readInt32() {
    std::int32_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::uint32_t> Parcel::readUint32() {
    std::uint32_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::int64_t> Parcel::readInt64() {
    std::int64_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<std::uint64_t> Parcel::readUint64() {
    std::uint64_t result;
    const std::uint8_t *cursor = readInplace(sizeof(result));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&result, cursor, sizeof(result));
    return result;
}

std::optional<BinderRef> Parcel::readBinderRef() {
    std::uint32_t offset = mDataPos;
    std::uint32_t i = 0;
    for (; i < mOffsetsSize; i++) {
        if (mOffsets[i] == offset)
            break;
    }
    if (i == mOffsetsSize)
        return std::nullopt;

    struct minib_object_ref ref;
    const std::uint8_t *cursor = readInplace(sizeof(ref));
    if (!cursor)
        return std::nullopt;
    std::memcpy(&ref, cursor, sizeof(ref));
    return BinderRef{ ref.ref, ref.type };
}

std::shared_ptr<Binder> Parcel::readBinder() {
    auto ref = readBinderRef();
    if (!ref)
        return nullptr;
    return Binder::at(*ref);
}

const std::uint8_t *Parcel::readInplace(std::uint32_t size) {
    if (!size || !mBuffer || dataAvailable() < size)
        return nullptr;
    const std::uint8_t *cursor = mBuffer + mDataPos;
    mDataPos = alignUp(mDataPos + size);
    return cursor;
}

template <> std::optional<bool> Parcel::readIntegral() {
    return readBoolean();
}

template <> std::optional<int8_t> Parcel::readIntegral() {
    return readInt8();
}

template <> std::optional<uint8_t> Parcel::readIntegral() {
    return readUint8();
}

template <> std::optional<int16_t> Parcel::readIntegral() {
    return readInt16();
}

template <> std::optional<uint16_t> Parcel::readIntegral() {
    return readUint16();
}

template <> std::optional<int32_t> Parcel::readIntegral() {
    return readInt32();
}

template <> std::optional<uint32_t> Parcel::readIntegral() {
    return readUint32();
}

template <> std::optional<int64_t> Parcel::readIntegral() {
    return readInt64();
}

template <> std::optional<uint64_t> Parcel::readIntegral() {
    return readUint64();
}

std::uint32_t Parcel::alignUp(std::uint32_t pos) {
    return (pos + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

std::uint8_t *Parcel::writeCursor(std::uint32_t size) {
    std::uint32_t end = alignUp(mDataPos + size);
    if (end > mCapacity || mReadOnly)
        allocate(end);
    if (end > mSize)
        mSize = end;
    std::uint8_t *cursor = mBuffer + mDataPos;
    mDataPos = end;
    return cursor;
}

void Parcel::allocate(std::uint32_t size) {
    std::uint32_t alignedSize = alignUp(size);
    std::uint32_t alignedHalfSize = alignUp(size >> 1);
    std::uint32_t capacity;
    if (alignedHalfSize <= UINT_MAX - alignedSize)
        capacity = alignedSize + alignedHalfSize;
    else
        capacity = UINT_MAX;
    if (capacity <= mCapacity)
        return;
    if (mCapacity == UINT_MAX)
        throw std::runtime_error("Parcel size is too big");

    uint8_t *buffer = new uint8_t[capacity];
    std::memcpy(buffer, mBuffer, mSize);
    if (mFreeBuffer && mBuffer)
        mFreeBuffer(mBuffer);
    mFreeBuffer = freeHeapBuffer;
    mBuffer = buffer;
    mCapacity = capacity;
    mReadOnly = false;
}

void Parcel::allocateOffset() {
    if (mOffsetsSize == UINT_MAX)
        throw std::runtime_error("Parcel contains too many binders");
    if (mOffsetsSize < mOffsetsCapacity)
        return;
    std::uint32_t newSize = mOffsetsSize + 1;
    std::uint32_t capacity;
    if ((newSize >> 1) <= UINT_MAX - newSize)
        capacity = newSize + (newSize >> 1);
    else
        capacity = UINT_MAX;

    if (mReadOnly) {
        uint8_t *buffer = new uint8_t[mCapacity];
        std::memcpy(buffer, mBuffer, mSize);
        if (mFreeBuffer && mBuffer)
            mFreeBuffer(mBuffer);
        mFreeBuffer = freeHeapBuffer;
        mBuffer = buffer;
        mReadOnly = false;
    }

    std::uint32_t *offsets = new std::uint32_t[capacity];
    std::memcpy(offsets, mOffsets, mOffsetsSize * sizeof(std::uint32_t));
    mOffsets = offsets;
    mOffsetsCapacity = capacity;
}

std::ostream &operator<<(std::ostream &os, const Parcel &parcel) {
    auto buffer = parcel.buffer();
    for (uint32_t i = 0; i < parcel.size(); i++)
        os << std::format("{:02x} ", static_cast<unsigned char>(buffer[i]));
    return os;
}

} // namespace minibinder
