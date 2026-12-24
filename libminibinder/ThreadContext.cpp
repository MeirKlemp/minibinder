#include <minibinder/ThreadContext.h>

#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <sys/ioctl.h>
#include <climits>

namespace minibinder {

struct ThreadContext::Impl {
    Parcel mOut = Parcel(MINIB_DEFAULT_WRITE_READ_SIZE);
    Parcel mIn = Parcel(MINIB_DEFAULT_WRITE_READ_SIZE);

    bool looper = false;
    bool sendingTransaction = false;
    pid_t callingPid = getpid();
    uid_t callingUid = getuid();
};

ThreadContext::Impl &ThreadContext::impl() {
    thread_local Impl s;
    return s;
}

static std::unique_ptr<Parcel> createIpcParcel(struct minib_transaction_data &td) {
    std::unique_ptr<Parcel> parcel;

    if (td.size) {
        const std::uint8_t *base = ProcessState::base();
        const std::uint8_t *buffer = base + td.buffer;
        auto *offsets = reinterpret_cast<const std::uint32_t *>(base + td.offsets);
        parcel = std::make_unique<Parcel>(buffer, td.size, offsets, td.nr_offsets,
                                          ThreadContext::freeBuffer);
    } else {
        parcel = std::make_unique<Parcel>();
        parcel->setError(td.buffer);
    }

    return parcel;
}

std::unique_ptr<Parcel> ThreadContext::transact(BinderRef ref, std::uint32_t code,
                                                std::unique_ptr<Parcel> data,
                                                std::uint32_t flags) {
    Impl &s = impl();
    s.sendingTransaction = true;

    struct minib_transaction_data td;
    std::memset(&td, 0, sizeof(td));
    td.target.ref = ref.ref;
    td.target.type = ref.type;
    td.code = code;
    td.flags = flags;
    td.buffer = reinterpret_cast<std::uintptr_t>(data->data());
    td.size = data->size();
    td.offsets = reinterpret_cast<std::uintptr_t>(data->offsets());
    td.nr_offsets = data->offsetsSize();

    writeCommand(MBC_TRANSACTION, &td, sizeof(td));
    auto response = waitForResponse();

    s.sendingTransaction = false;
    return response;
}

void ThreadContext::freeBuffer(const std::uint8_t *buffer) {
    Impl &s = impl();
    struct minib_free_buffer fb{ static_cast<uintptr_t>(buffer -
                                                        ProcessState::base()) };
    s.mOut.writeUint32(MBC_FREE_BUFFER);
    std::uint8_t *dest = s.mOut.writeInplace(sizeof(fb));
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
    s.looper = true;
    writeCommand(MBC_ENTER_LOOPER, nullptr, 0);
    while (s.looper) {
        if (talkWithDriver())
            break;

        auto cmd = s.mIn.readUint32();
        if (!cmd)
            continue;

        executeCommand(*cmd);
    }
}

void ThreadContext::exitThreadPool() {
    Impl &s = impl();
    s.looper = false;
    writeCommand(MBC_EXIT_LOOPER, nullptr, 0);
}

void ThreadContext::flushCommands() {
    talkWithDriver(false);
}

void ThreadContext::flushCommandsIfNeeded() {
    Impl &s = impl();
    if (!s.looper && !s.sendingTransaction)
        flushCommands();
}

bool ThreadContext::isLooper() {
    return impl().looper;
}

pid_t ThreadContext::callingPid() {
    return impl().callingPid;
}

uid_t ThreadContext::callingUid() {
    return impl().callingUid;
}

void ThreadContext::writeCommand(std::uint32_t cmd, void *buffer,
                                 std::size_t size) {
    Impl &s = impl();
    s.mOut.writeUint32(cmd);
    if (size) {
        std::uint8_t *dest = s.mOut.writeInplace(size);
        std::memcpy(dest, buffer, size);
    }
    flushCommandsIfNeeded();
}

std::unique_ptr<Parcel> ThreadContext::waitForResponse(bool onlyConfirm) {
    Impl &s = impl();
    std::int32_t error = 0;

    while (!error) {
        if ((error = talkWithDriver()))
            break;

        auto cmd = s.mIn.readUint32();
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
            const uint8_t *src = s.mIn.readInplace(sizeof(td));
            if (!src)
                throw "MBR_REPLY command payload is null";
            std::memcpy(&td, src, sizeof(td));
            return createIpcParcel(td);
        }
        case MBR_DEAD_REPLY:
        case MBR_FAILED_REPLY: {
            error = loadErrorReason();
            break;
        }
        default: {
            executeCommand(*cmd);
            break;
        }
        }
    }

    auto errorParcel = std::make_unique<Parcel>();
    errorParcel->setError(error);
    return errorParcel;
}

std::int32_t ThreadContext::talkWithDriver(bool doReceive) {
    Impl &s = impl();
    int fd = ProcessState::fd();
    struct minib_write_read wr = {
        .write_size = s.mOut.size(),
        .write_consumed = 0,
        .write_buffer = reinterpret_cast<std::uintptr_t>(s.mOut.data()),
        .read_size = s.mIn.capacity(),
        .read_consumed = 0,
        .read_buffer = reinterpret_cast<std::uintptr_t>(s.mIn.data()),
    };

    if (!doReceive || s.mIn.dataAvailable())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        return -errno;

    s.mOut.setDataPosition(0);
    s.mOut.setSize(0);
    s.mIn.setDataPosition(0);
    s.mIn.setSize(wr.read_consumed);
    return 0;
}

void ThreadContext::executeCommand(std::uint32_t cmd) {
    // TODO fatal on unknown command or incomplete command.
    Impl &s = impl();
    std::uint32_t cmdSize = _IOC_SIZE(cmd);

    if (s.mIn.dataAvailable() < cmdSize)
        return;

    switch (cmd) {
    case MBR_TRANSACTION: {
        struct minib_transaction_data td;
        const uint8_t *src = s.mIn.readInplace(sizeof(td));
        std::memcpy(&td, src, sizeof(td));
        auto binder = Binder::at({ td.target.ref, td.target.type });
        if (!binder)
            throw;
        pid_t origCallingPid = s.callingPid;
        uid_t origCallingUid = s.callingUid;
        s.callingPid = td.sender_pid;
        s.callingUid = td.sender_euid;
        auto data = createIpcParcel(td);
        auto reply = binder->transact(td.code, std::move(data), td.flags);
        bool ok = replyTransaction(std::move(reply));
        s.callingPid = origCallingPid;
        s.callingUid = origCallingUid;
        if (!ok)
            throw;
        break;
    }
    case MBR_ACQUIRE: {
        struct minib_object_ref ref;
        const uint8_t *src = s.mIn.readInplace(sizeof(ref));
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
        const uint8_t *src = s.mIn.readInplace(sizeof(ref));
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

bool ThreadContext::replyTransaction(std::unique_ptr<Parcel> reply) {
    struct minib_transaction_data td;
    std::memset(&td, 0, sizeof(td));

    if (reply->error())
        td.buffer = reply->error();
    else {
        bool emptyReply = reply == nullptr || reply->size() == 0;
        if (!emptyReply) {
            td.buffer = reinterpret_cast<std::uintptr_t>(reply->data());
            td.size = reply->size();
            td.offsets = reinterpret_cast<std::uintptr_t>(reply->offsets());
            td.nr_offsets = reply->offsetsSize();
        }
    }

    writeCommand(MBC_REPLY, &td, sizeof(td));
    auto errorParcel = waitForResponse(/* onlyConfirm = */ true);
    return errorParcel == nullptr;
}

std::int32_t ThreadContext::loadErrorReason() {
    std::int32_t error = 0;
    if (ioctl(ProcessState::fd(), MINIB_GET_EXTENDED_ERROR, &error) < 0)
        throw;
    return error;
}

} // namespace minibinder
