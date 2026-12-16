#include <minibinder/ThreadContext.h>

#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <sys/ioctl.h>
#include <climits>

namespace minibinder {

struct ThreadContext::Impl {
    std::unique_ptr<Parcel> mOut =
        std::make_unique<Parcel>(MINIB_DEFAULT_WRITE_READ_SIZE);
    std::unique_ptr<Parcel> mIn =
        std::make_unique<Parcel>(MINIB_DEFAULT_WRITE_READ_SIZE);

    bool mLooper = false;
    bool mSendingTransaction = false;
    int mError = 0;
    std::optional<std::uint32_t> mCallingPid = 0;
    std::optional<std::uint32_t> mCallingUid = 0;
};

ThreadContext::Impl &ThreadContext::impl() {
    thread_local Impl s;
    return s;
}

static std::shared_ptr<Parcel> createIpcParcel(struct minib_transaction_data &td) {
    if (!td.size)
        return nullptr;

    const std::uint8_t *base = ProcessState::base();
    std::uint8_t *buffer = (std::uint8_t *)(base + td.buffer);
    std::uint32_t *offsets = (std::uint32_t *)(base + td.offsets);
    return std::make_shared<Parcel>(buffer, td.size, offsets, td.nr_offsets,
                                    ThreadContext::freeBuffer,
                                    /* readOnly = */ true);
}

std::shared_ptr<Parcel> ThreadContext::transact(BinderRef ref, std::uint32_t code,
                                                std::shared_ptr<const Parcel> data,
                                                std::uint32_t flags) {
    Impl &s = impl();
    struct minib_transaction_data td;

    s.mSendingTransaction = true;
    std::memset(&td, 0, sizeof(td));
    td.target.ref = ref.ref;
    td.target.type = ref.type;
    td.code = code;
    td.flags = flags;
    td.buffer = reinterpret_cast<std::uintptr_t>(data->buffer());
    td.size = data->size();
    td.offsets = reinterpret_cast<std::uintptr_t>(data->offsets());
    td.nr_offsets = data->offsetsSize();

    writeCommand(MBC_TRANSACTION, &td, sizeof(td));
    auto response = waitForResponse();
    s.mSendingTransaction = false;
    return response;
}

void ThreadContext::freeBuffer(const std::uint8_t *buffer) {
    Impl &s = impl();
    struct minib_free_buffer fb{ static_cast<uintptr_t>(buffer -
                                                        ProcessState::base()) };
    s.mOut->writeUint32(MBC_FREE_BUFFER);
    std::uint8_t *dest = s.mOut->writeInplace(sizeof(fb));
    std::memcpy(dest, &fb, sizeof(fb));
    flushCommandsIfNeeded();
}

void ThreadContext::acquireBinder(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    writeCommand(MBC_ACQUIRE, &obj_ref, sizeof(obj_ref));
}

void ThreadContext::releaseBinder(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    writeCommand(MBC_RELEASE, &obj_ref, sizeof(obj_ref));
}

bool ThreadContext::setContextManager(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    if (ioctl(ProcessState::fd(), MINIB_SET_CTX_MANAGER, &obj_ref) < 0)
        return false;
    return true;
}

void ThreadContext::enterThreadPool() {
    Impl &s = impl();
    s.mLooper = true;
    writeCommand(MBC_ENTER_LOOPER, nullptr, 0);
    while (s.mLooper) {
        if (talkWithDriver())
            break;

        auto cmd = s.mIn->readUint32();
        if (!cmd)
            continue;

        executeCommand(*cmd);
    }
}

void ThreadContext::exitThreadPool() {
    Impl &s = impl();
    s.mLooper = false;
    writeCommand(MBC_EXIT_LOOPER, nullptr, 0);
}

void ThreadContext::flushCommands() {
    talkWithDriver(false);
}

void ThreadContext::flushCommandsIfNeeded() {
    Impl &s = impl();
    if (!s.mLooper && !s.mSendingTransaction)
        flushCommands();
}

bool ThreadContext::isLooper() {
    return impl().mLooper;
}

int ThreadContext::error() {
    return impl().mError;
}

std::optional<std::uint32_t> ThreadContext::callingPid() {
    return impl().mCallingPid;
}

std::optional<std::uint32_t> ThreadContext::callingUid() {
    return impl().mCallingUid;
}

void ThreadContext::writeCommand(std::uint32_t cmd, void *buffer,
                                 std::size_t size) {
    Impl &s = impl();
    s.mOut->writeUint32(cmd);
    if (size) {
        std::uint8_t *dest = s.mOut->writeInplace(size);
        std::memcpy(dest, buffer, size);
    }
    flushCommandsIfNeeded();
}

std::shared_ptr<Parcel> ThreadContext::waitForResponse(bool onlyConfirm) {
    Impl &s = impl();

    while (true) {
        if (talkWithDriver())
            return nullptr;

        auto cmd = s.mIn->readUint32();
        if (!cmd)
            continue;

        switch (*cmd) {
        case MBR_TRANSACTION_COMPLETE: {
            if (onlyConfirm)
                return nullptr;
            break;
        }
        case MBR_REPLY: {
            struct minib_transaction_data td;
            const uint8_t *src = s.mIn->readInplace(sizeof(td));
            if (!src)
                throw "MBR_REPLY command payload is null";
            std::memcpy(&td, src, sizeof(td));
            return createIpcParcel(td);
        }
        case MBR_DEAD_REPLY:
        case MBR_FAILED_REPLY: {
            loadErrorReason();
            return nullptr;
        }
        default: {
            executeCommand(*cmd);
            break;
        }
        }
    }
}

int ThreadContext::talkWithDriver(bool doReceive) {
    Impl &s = impl();
    int fd = ProcessState::fd();
    struct minib_write_read wr = {
        .write_size = s.mOut->size(),
        .write_consumed = 0,
        .write_buffer = reinterpret_cast<std::uintptr_t>(s.mOut->buffer()),
        .read_size = s.mIn->capacity(),
        .read_consumed = 0,
        .read_buffer = reinterpret_cast<std::uintptr_t>(s.mIn->buffer()),
    };

    if (!doReceive || s.mIn->size())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        return -errno;

    s.mOut->setDataPosition(0);
    s.mOut->setSize(0);
    s.mIn->setDataPosition(0);
    s.mIn->setSize(wr.read_consumed);
    return 0;
}

void ThreadContext::executeCommand(std::uint32_t cmd) {
    // TODO fatal on unknown command or incomplete command.
    Impl &s = impl();
    std::uint32_t cmdSize = _IOC_SIZE(cmd);

    if (s.mIn->dataAvailable() < cmdSize)
        return;

    switch (cmd) {
    case MBR_TRANSACTION: {
        struct minib_transaction_data td;
        const uint8_t *src = s.mIn->readInplace(sizeof(td));
        std::memcpy(&td, src, sizeof(td));
        auto binder = Binder::at({ td.target.ref, td.target.type });
        if (!binder)
            return;
        s.mCallingPid = td.sender_pid;
        s.mCallingUid = td.sender_euid;
        auto data = createIpcParcel(td);
        auto reply = binder->transact(td.code, data, td.flags);
        if (!replyTransaction(reply))
            return;
        s.mCallingPid = std::nullopt;
        s.mCallingUid = std::nullopt;
        break;
    }
    case MBR_ACQUIRE: {
        struct minib_object_ref ref;
        const uint8_t *src = s.mIn->readInplace(sizeof(ref));
        std::memcpy(&ref, src, sizeof(ref));
        auto binder = Binder::at({ ref.ref, ref.type });
        if (!binder)
            return;
        ProcessState::holdBinder(binder);
        writeCommand(MBC_ACQUIRE_DONE, &ref, sizeof(ref));
        break;
    }
    case MBR_RELEASE: {
        struct minib_object_ref ref;
        const uint8_t *src = s.mIn->readInplace(sizeof(ref));
        std::memcpy(&ref, src, sizeof(ref));
        auto binder = Binder::at({ ref.ref, ref.type });
        if (!binder)
            return;
        ProcessState::unholdBinder(binder);
        break;
    }
    default: {
        break;
    }
    }
}

bool ThreadContext::replyTransaction(std::shared_ptr<const Parcel> reply) {
    Impl &s = impl();
    struct minib_transaction_data td;
    std::memset(&td, 0, sizeof(td));

    bool emptyReply = reply == nullptr || reply->size() == 0;
    if (!emptyReply) {
        td.buffer = reinterpret_cast<std::uintptr_t>(reply->buffer());
        td.size = reply->size();
        td.offsets = reinterpret_cast<std::uintptr_t>(reply->offsets());
        td.nr_offsets = reply->offsetsSize();
    }

    writeCommand(MBC_REPLY, &td, sizeof(td));
    waitForResponse(/* onlyConfirm = */ true);
    if (s.mError)
        return false;
    return true;
}

void ThreadContext::loadErrorReason() {
    Impl &s = impl();
    int err = 0;
    s.mError = 0;
    if (ioctl(ProcessState::fd(), MINIB_GET_EXTENDED_ERROR, &err) < 0)
        return;
    s.mError = err;
}

} // namespace minibinder
