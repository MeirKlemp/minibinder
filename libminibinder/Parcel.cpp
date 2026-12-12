#include <minibinder/Parcel.h>

#include <minibinder/Binder.h>
#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

#include <format>

namespace minibinder {

std::shared_ptr<Parcel> Parcel::fromIPC(const void *buffer, uint32_t size,
                                        const uint32_t *offsets,
                                        uint32_t offsetsSize) {
    auto data = std::make_unique<IpcDataHolder>(buffer, size, offsets, offsetsSize);
    return std::make_shared<Parcel>(std::move(data));
}

std::shared_ptr<Parcel> Parcel::Builder::build() {
    return std::make_shared<Parcel>(std::move(mData));
}

template <> Parcel::Builder &Parcel::Builder::write(BinderRef ref) {
    struct minib_object_ref src{ ref.ref, ref.type, 0 };

    alignBuffer(MINIB_OBJECT_REF_ALIGNMENT);
    uint32_t offset = static_cast<uint32_t>(mData->mBuffer.size());
    auto r = reinterpret_cast<const char *>(&src);

    mData->mBuffer.insert(mData->mBuffer.end(), r, r + sizeof(src));
    mData->mOffsets.push_back(offset);
    mData->mBinders.push_back(Binder::at(ref));
    return *this;
}

template <> std::optional<BinderRef> Parcel::Reader::read() {
    struct minib_object_ref result;

    auto start = locate(sizeof(result), MINIB_OBJECT_REF_ALIGNMENT);
    if (!start)
        return std::nullopt;

    std::memcpy(&result, mParcel->getBuffer() + *start, sizeof(result));
    if (result.type != MINIB_HANDLE && result.type != MINIB_PTR)
        return std::nullopt;

    return BinderRef{ result.ref, result.type };
}

template <> std::optional<std::shared_ptr<Binder>> Parcel::Reader::read() {
    auto ref = read<BinderRef>();
    if (!ref)
        return std::nullopt;
    return Binder::at(*ref);
}

Parcel::IpcDataHolder::~IpcDataHolder() {
    ThreadContext::instance().freeBuffer(mBuffer);
}

std::ostream &operator<<(std::ostream &os, const Parcel &parcel) {
    auto buffer = parcel.getBuffer();
    for (uint32_t i = 0; i < parcel.getSize(); i++)
        os << std::format("{:02x} ", static_cast<unsigned char>(buffer[i]));
    return os;
}

} // namespace minibinder
