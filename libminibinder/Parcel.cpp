#include <minibinder/Parcel.h>

#include <minibinder/Binder.h>
#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

#include <algorithm>
#include <format>
#include <stdexcept>
#include <utility>

namespace minibinder {

Parcel::Parcel(const std::uint8_t *buffer, std::uint32_t size,
               const std::uint32_t *offsets, std::uint32_t offsetsSize,
               FreeDataBuffer *freeDataBuffer)
    : mBorrowed{ { buffer, size }, { offsets, offsetsSize }, freeDataBuffer },
      mSize(size), mDataPos(0), mError(0) {
    if (size % ALIGNMENT != 0 || (!buffer && size)) {
        releaseBorrowed();
        throw std::invalid_argument("Parcel: bad borrowed parcel");
    }
}

Parcel::Parcel(std::uint32_t capacity) : mData(alignUp(capacity)) {
}

Parcel::Parcel(const Parcel &other)
    : mData(other.dataSpan().begin(), other.dataSpan().end()),
      mOffsets(other.offsetsSpan().begin(), other.offsetsSpan().end()),
      mBinders(other.isBorrowed() ? other.resolveBinders() : other.mBinders),
      mSize(other.mSize), mDataPos(other.mDataPos), mError(other.mError) {
}

Parcel::Parcel(Parcel &&other) noexcept {
    swap(other);
}

Parcel &Parcel::operator=(Parcel other) noexcept {
    swap(other);
    return *this;
}

Parcel::~Parcel() {
    releaseBorrowed();
}

void Parcel::swap(Parcel &other) noexcept {
    std::swap(mData, other.mData);
    std::swap(mOffsets, other.mOffsets);
    std::swap(mBinders, other.mBinders);
    std::swap(mBorrowed, other.mBorrowed);
    std::swap(mError, other.mError);
    std::swap(mSize, other.mSize);
    std::swap(mDataPos, other.mDataPos);
}

bool Parcel::isBorrowed() const {
    return mBorrowed.data.data() != nullptr;
}

std::span<const std::uint8_t> Parcel::dataSpan() const {
    return { data(), mSize };
}

std::span<const std::uint32_t> Parcel::offsetsSpan() const {
    return { offsets(), offsetsSize() };
}

const std::uint8_t *Parcel::data() const {
    return isBorrowed() ? mBorrowed.data.data() : mData.data();
}

void Parcel::ensureCapacity(std::uint32_t required) {
    makeOwned();
    if (required <= mData.size())
        return;
    std::uint64_t grown = static_cast<std::uint64_t>(required) + required / 2;
    mData.resize(alignUp(
        static_cast<std::uint32_t>(std::min<std::uint64_t>(grown, MAX_SIZE))));
}

void Parcel::makeOwned() {
    if (!isBorrowed())
        return;
    mData.assign(mBorrowed.data.begin(), mBorrowed.data.end());
    mOffsets.assign(mBorrowed.offsets.begin(), mBorrowed.offsets.end());
    mBinders = resolveBinders();
    releaseBorrowed();
}

std::vector<std::shared_ptr<Binder>> Parcel::resolveBinders() const {
    std::vector<std::shared_ptr<Binder>> binders;
    binders.reserve(offsetsSize());
    for (std::uint32_t offset : offsetsSpan()) {
        minib_object_ref ref;
        std::memcpy(&ref, data() + offset, sizeof(ref));
        binders.push_back(Binder::at({ ref.ref, ref.type }));
    }
    return binders;
}

void Parcel::dropBindersBetween(std::uint32_t start, std::uint32_t end) {
    auto isInside = [start, end](std::uint32_t offset) {
        return offset < end && offset + sizeof(minib_object_ref) > start;
    };
    if (start >= end)
        return;
    if (std::ranges::none_of(offsetsSpan(), isInside))
        return;

    makeOwned();
    std::size_t kept = 0;
    for (std::size_t i = 0; i < mOffsets.size(); i++) {
        if (isInside(mOffsets[i]))
            continue;
        mOffsets[kept] = mOffsets[i];
        mBinders[kept] = std::move(mBinders[i]);
        kept++;
    }
    mOffsets.resize(kept);
    mBinders.resize(kept);
}

void Parcel::releaseBorrowed() {
    if (mBorrowed.free && mBorrowed.data.data())
        mBorrowed.free(mBorrowed.data.data());
    mBorrowed = {};
}

std::uint32_t Parcel::size() const {
    return mSize;
}

std::uint32_t Parcel::capacity() const {
    return isBorrowed() ? mBorrowed.data.size() : mData.size();
}

const std::uint32_t *Parcel::offsets() const {
    return isBorrowed() ? mBorrowed.offsets.data() : mOffsets.data();
}

std::uint32_t Parcel::offsetsSize() const {
    return isBorrowed() ? mBorrowed.offsets.size() : mOffsets.size();
}

std::uint32_t Parcel::dataPosition() const {
    return mDataPos;
}

std::uint32_t Parcel::dataAvailable() const {
    return mSize - mDataPos;
}

std::int32_t Parcel::error() const {
    return mError;
}

void Parcel::setDataPosition(std::uint32_t pos) {
    if (pos > mSize)
        throw std::invalid_argument("setDataPosition: pos greater than size");
    if (pos % ALIGNMENT != 0)
        throw std::invalid_argument("setDataPosition: pos is not aligned");
    mDataPos = pos;
}

void Parcel::setSize(std::uint32_t size) {
    if (size > capacity())
        throw std::invalid_argument("setSize: size greater than capacity");
    if (size % ALIGNMENT != 0)
        throw std::invalid_argument("setSize: size is not aligned");
    dropBindersBetween(size, mSize);
    mSize = size;
    mDataPos = std::min(mSize, mDataPos);
}

void Parcel::setError(std::int32_t error) {
    mError = error;
}

void Parcel::clearError() {
    setError(0);
}

std::uint8_t *Parcel::writeInplace(std::uint32_t size) {
    std::uint32_t start = mDataPos;
    if (start > MAX_SIZE - size)
        throw std::length_error("Parcel size is too big");
    std::uint32_t end = alignUp(start + size);

    ensureCapacity(end);
    dropBindersBetween(start, std::min(end, mSize));
    std::uint8_t *cursor = mData.data() + start;
    std::memset(cursor, 0, end - start);

    mDataPos = end;
    mSize = std::max(end, mSize);
    return cursor;
}

template <class T> void Parcel::writeRaw(const T &val) {
    std::memcpy(writeInplace(sizeof(val)), &val, sizeof(val));
}

void Parcel::writeBoolean(bool val) {
    writeRaw<std::uint8_t>(val);
}

void Parcel::writeInt8(std::int8_t num) {
    writeRaw(num);
}

void Parcel::writeUint8(std::uint8_t num) {
    writeRaw(num);
}

void Parcel::writeInt16(std::int16_t num) {
    writeRaw(num);
}

void Parcel::writeUint16(std::uint16_t num) {
    writeRaw(num);
}

void Parcel::writeInt32(std::int32_t num) {
    writeRaw(num);
}

void Parcel::writeUint32(std::uint32_t num) {
    writeRaw(num);
}

void Parcel::writeInt64(std::int64_t num) {
    writeRaw(num);
}

void Parcel::writeUint64(std::uint64_t num) {
    writeRaw(num);
}

void Parcel::writeBinder(std::shared_ptr<Binder> binder) {
    if (!binder)
        throw std::invalid_argument("binder is null");
    BinderRef ref = binder->ref();
    // The driver rejects object refs that are not 8 bytes aligned.
    std::uint32_t offset = alignUp(mDataPos, MINIB_OBJECT_REF_ALIGNMENT);
    writeInplace(offset - mDataPos);
    writeRaw(minib_object_ref{ ref.ref, ref.type, 0 });
    mOffsets.push_back(offset);
    mBinders.push_back(std::move(binder));
}

void Parcel::writeString(std::string_view str) {
    writeRange(str);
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

const std::uint8_t *Parcel::readInplace(std::uint32_t size) {
    if (!size || dataAvailable() < size)
        return nullptr;
    const std::uint8_t *cursor = data() + mDataPos;
    mDataPos = alignUp(mDataPos + size);
    return cursor;
}

template <class T> std::optional<T> Parcel::readRaw() {
    const std::uint8_t *cursor = readInplace(sizeof(T));
    if (!cursor)
        return std::nullopt;
    T val;
    std::memcpy(&val, cursor, sizeof(val));
    return val;
}

std::optional<bool> Parcel::readBoolean() {
    auto byte = readRaw<std::uint8_t>();
    if (!byte)
        return std::nullopt;
    return *byte != 0;
}

std::optional<std::int8_t> Parcel::readInt8() {
    return readRaw<std::int8_t>();
}

std::optional<std::uint8_t> Parcel::readUint8() {
    return readRaw<std::uint8_t>();
}

std::optional<std::int16_t> Parcel::readInt16() {
    return readRaw<std::int16_t>();
}

std::optional<std::uint16_t> Parcel::readUint16() {
    return readRaw<std::uint16_t>();
}

std::optional<std::int32_t> Parcel::readInt32() {
    return readRaw<std::int32_t>();
}

std::optional<std::uint32_t> Parcel::readUint32() {
    return readRaw<std::uint32_t>();
}

std::optional<std::int64_t> Parcel::readInt64() {
    return readRaw<std::int64_t>();
}

std::optional<std::uint64_t> Parcel::readUint64() {
    return readRaw<std::uint64_t>();
}

std::shared_ptr<Binder> Parcel::readBinder() {
    std::uint32_t offset = alignUp(mDataPos, MINIB_OBJECT_REF_ALIGNMENT);
    if (offset > mSize ||
        std::ranges::find(offsetsSpan(), offset) == offsetsSpan().end())
        return nullptr;

    std::uint32_t saved = mDataPos;
    mDataPos = offset;
    auto ref = readRaw<minib_object_ref>();
    if (!ref) {
        mDataPos = saved;
        return nullptr;
    }

    return Binder::at(BinderRef{ ref->ref, ref->type });
}

std::optional<std::string> Parcel::readString() {
    return readRange<std::string>();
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

template <> void Parcel::writeParcelable(const Parcel &parcel) {
    if (&parcel == this) {
        writeParcelable(Parcel(parcel));
        return;
    }

    writeUint32(parcel.size());
    writeInt32(parcel.error());

    // Keeps the binders inside aligned.
    writeInplace(alignUp(mDataPos, MINIB_OBJECT_REF_ALIGNMENT) - mDataPos);
    std::uint32_t start = mDataPos;
    std::ranges::copy(parcel.dataSpan(), writeInplace(parcel.size()));

    // The driver only knows the offsets of the outermost parcel.
    for (std::uint32_t offset : parcel.offsetsSpan())
        mOffsets.push_back(start + offset);
    auto binders = parcel.isBorrowed() ? parcel.resolveBinders() : parcel.mBinders;
    mBinders.insert(mBinders.end(), binders.begin(), binders.end());
}

template <> std::optional<Parcel> Parcel::readParcelable() {
    std::uint32_t saved = mDataPos;
    auto size = readUint32();
    auto error = readInt32();
    std::uint32_t start = alignUp(mDataPos, MINIB_OBJECT_REF_ALIGNMENT);
    if (!size || !error || *size % ALIGNMENT != 0 || start > mSize ||
        *size > mSize - start) {
        mDataPos = saved;
        return std::nullopt;
    }
    std::uint32_t end = start + *size;

    Parcel parcel;
    parcel.mData.assign(data() + start, data() + end);
    parcel.mSize = *size;
    parcel.mError = *error;
    for (std::uint32_t offset : offsetsSpan()) {
        if (offset >= start && offset + sizeof(minib_object_ref) <= end)
            parcel.mOffsets.push_back(offset - start);
    }
    parcel.mBinders = parcel.resolveBinders();

    mDataPos = end;
    return parcel;
}

std::uint32_t Parcel::alignUp(std::uint32_t pos, std::uint32_t alignment) {
    return (pos + alignment - 1) / alignment * alignment;
}

std::ostream &operator<<(std::ostream &os, const Parcel &parcel) {
    for (std::uint8_t byte : parcel.dataSpan())
        os << std::format("{:02x} ", byte);
    return os;
}

} // namespace minibinder
