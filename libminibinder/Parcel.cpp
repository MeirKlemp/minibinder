#include <minibinder/Parcel.h>

#include <minibinder/ThreadContext.h>

#include <uapi/minibinder.h>

using namespace minibinder;

std::shared_ptr<Parcel> Parcel::fromIPC(void *buffer, uint32_t size,
                                        uint32_t *offsets, uint32_t offsetsSize) {
    auto data = std::make_unique<IpcDataHolder>(buffer, size, offsets, offsetsSize);
    return std::make_shared<Parcel>(std::move(data));
}

std::shared_ptr<Parcel> Parcel::Builder::build() {
    return std::make_shared<Parcel>(std::move(mData));
}

Parcel::Builder &Parcel::Builder::write(Binder::Ref ref) {
    // TODO lock this.
    uint32_t offset = static_cast<uint32_t>(mData->mBuffer.size());
    mData->mOffsets.push_back(offset);
    write(static_cast<__u64>(ref.ref));
    write(static_cast<__u32>(ref.type));
    write(static_cast<__u32>(0));
    return *this;
}

std::optional<Binder::Ref> Parcel::Reader::read() {
    auto optRef = read<__u64>();
    auto optType = read<__u32>();
    auto optPad = read<__u32>();
    if (!optPad || !optType || !optRef)
        return std::nullopt;
    if (optType.value() != MINIB_HANDLE && optType.value() != MINIB_PTR)
        return std::nullopt;
    return Binder::Ref{ optRef.value(), optType.value() };
}

Parcel::IpcDataHolder::~IpcDataHolder() {
    ThreadContext::instance().freeBuffer(mBuffer);
}
