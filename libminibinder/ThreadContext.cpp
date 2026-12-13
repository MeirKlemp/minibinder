#include <minibinder/ThreadContext.h>

#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <sys/ioctl.h>
#include <climits>

namespace minibinder {

struct ThreadContext::Impl {
    CommandBuffer mOut = MINIB_DEFAULT_WRITE_READ_SIZE;
    CommandBuffer mIn = MINIB_DEFAULT_WRITE_READ_SIZE;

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

static std::shared_ptr<const Parcel>
createIpcParcel(struct minib_transaction_data &td) {
    if (!td.size)
        return nullptr;
    const std::uint8_t *base = ProcessState::base();
    return Parcel::fromIPC(
        static_cast<const void *>(base + td.buffer), td.size,
        reinterpret_cast<const std::uint32_t *>(base + td.offsets), td.nr_offsets);
}

std::shared_ptr<const Parcel>
ThreadContext::transact(BinderRef ref, std::uint32_t code,
                        std::shared_ptr<const Parcel> data, std::uint32_t flags) {
    auto &s = impl();
    struct minib_transaction_data td;

    std::memset(&td, 0, sizeof(td));
    td.target.ref = ref.ref;
    td.target.type = ref.type;
    td.code = code;
    td.flags = flags;
    td.buffer = reinterpret_cast<std::uintptr_t>(data->getBuffer());
    td.size = data->getSize();
    td.offsets = reinterpret_cast<std::uintptr_t>(data->getOffsets());
    td.nr_offsets = data->getOffsetsSize();

    if (!addWriteBuffer(MBC_TRANSACTION, &td, sizeof(td)))
        return nullptr;
    s.mSendingTransaction = true;
    auto response = waitForResponse();
    s.mSendingTransaction = false;
    return response;
}

void ThreadContext::freeBuffer(const std::uint8_t *buffer) {
    struct minib_free_buffer fb{ static_cast<uintptr_t>(buffer -
                                                        ProcessState::base()) };
    addWriteBuffer(MBC_FREE_BUFFER, &fb, sizeof(fb));
    flushCommandsIfNeeded();
}

void ThreadContext::acquireBinder(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    addWriteBuffer(MBC_ACQUIRE, &obj_ref, sizeof(obj_ref));
    flushCommandsIfNeeded();
}

void ThreadContext::releaseBinder(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    addWriteBuffer(MBC_RELEASE, &obj_ref, sizeof(obj_ref));
    flushCommandsIfNeeded();
}

bool ThreadContext::setContextManager(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    if (ioctl(ProcessState::fd(), MINIB_SET_CTX_MANAGER, &obj_ref) < 0)
        return false;
    return true;
}

void ThreadContext::enterThreadPool() {
    auto &s = impl();
    s.mLooper = true;
    addWriteBuffer(MBC_ENTER_LOOPER, nullptr, 0);
    while (s.mLooper) {
        if (talkWithDriver())
            break;

        auto cmd = s.mIn.readCommand();
        if (!cmd)
            continue;

        executeCommand(*cmd);
    }
}

void ThreadContext::exitThreadPool() {
    auto &s = impl();
    s.mLooper = false;
    addWriteBuffer(MBC_EXIT_LOOPER, nullptr, 0);
    flushCommandsIfNeeded();
}

void ThreadContext::flushCommands() {
    talkWithDriver(false);
}

void ThreadContext::flushCommandsIfNeeded() {
    auto &s = impl();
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

bool ThreadContext::addWriteBuffer(std::uint32_t cmd, void *buffer,
                                   std::size_t size) {
    auto &s = impl();
    if (!s.mOut.canWrite(sizeof(cmd) + size))
        return false;

    s.mOut.writeCommand(cmd);
    if (size)
        s.mOut.write(buffer, size);

    return true;
}

std::shared_ptr<const Parcel> ThreadContext::waitForResponse(bool waitForReply) {
    std::optional<std::uint32_t> cmd;
    auto &s = impl();
    struct minib_transaction_data td;

    while (true) {
        if (talkWithDriver())
            return nullptr;

        cmd = s.mIn.readCommand();
        if (!cmd)
            continue;

        switch (*cmd) {
        case MBR_TRANSACTION_COMPLETE: {
            if (!waitForReply)
                return nullptr;
            break;
        }
        case MBR_REPLY: {
            if (s.mIn.read(&td, sizeof(td)) != sizeof(td))
                return nullptr; // TODO fatal error.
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
    auto &s = impl();
    int fd = ProcessState::fd();
    struct minib_write_read wr = {
        .write_size = (__u32)s.mOut.getSize(),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(std::uintptr_t)s.mOut.getBuffer(),
        .read_size = (__u32)s.mIn.getCapacity(),
        .read_consumed = 0,
        .read_buffer = (__aligned_u64)(std::uintptr_t)s.mIn.getBuffer(),
    };

    if (!doReceive || s.mIn.getSize())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    s.mOut.setEndPosition(0);
    s.mIn.setEndPosition(0);

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        return -errno;

    s.mIn.setEndPosition(wr.read_consumed);
    return 0;
}

void ThreadContext::executeCommand(std::uint32_t cmd) {
    // TODO fatal on unknown command or incomplete command.
    auto &s = impl();
    std::uint32_t cmdSize = _IOC_SIZE(cmd);

    if (!s.mIn.canRead(cmdSize))
        return;

    switch (cmd) {
    case MBR_TRANSACTION: {
        struct minib_transaction_data td;
        if (s.mIn.read(&td, sizeof(td)) != sizeof(td))
            return;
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
        if (s.mIn.read(&ref, sizeof(ref)) != sizeof(ref))
            return;
        auto binder = Binder::at({ ref.ref, ref.type });
        if (!binder)
            return;
        ProcessState::holdBinder(binder);
        if (!addWriteBuffer(MBC_ACQUIRE_DONE, &ref, sizeof(ref))) {
            ProcessState::unholdBinder(binder);
            return;
        }
        break;
    }
    case MBR_RELEASE: {
        struct minib_object_ref ref;
        if (s.mIn.read(&ref, sizeof(ref)) != sizeof(ref))
            return;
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
    auto &s = impl();
    struct minib_transaction_data td;
    std::memset(&td, 0, sizeof(td));

    bool emptyReply = reply == nullptr || reply->getSize() == 0;
    if (!emptyReply) {
        td.buffer = reinterpret_cast<std::uintptr_t>(reply->getBuffer());
        td.size = reply->getSize();
        td.offsets = reinterpret_cast<std::uintptr_t>(reply->getOffsets());
        td.nr_offsets = reply->getOffsetsSize();
    }

    if (!addWriteBuffer(MBC_REPLY, &td, sizeof(td)))
        return false;
    waitForResponse(false);
    if (s.mError)
        return false;
    return true;
}

void ThreadContext::loadErrorReason() {
    auto &s = impl();
    int err = 0;
    s.mError = 0;
    if (ioctl(ProcessState::fd(), MINIB_GET_EXTENDED_ERROR, &err) < 0)
        return;
    s.mError = err;
}

} // namespace minibinder
