#include <minibinder/ThreadContext.h>

#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <sys/ioctl.h>
#include <climits>

namespace minibinder {

static std::shared_ptr<const Parcel>
createIpcParcel(struct minib_transaction_data &td) {
    if (!td.size)
        return nullptr;
    const char *base =
        static_cast<const char *>(ProcessState::instance().getBase());
    return Parcel::fromIPC(
        static_cast<const void *>(base + td.buffer), td.size,
        reinterpret_cast<const std::uint32_t *>(base + td.offsets), td.nr_offsets);
}

std::shared_ptr<const Parcel>
ThreadContext::transact(BinderRef ref, std::uint32_t code,
                        std::shared_ptr<const Parcel> data, std::uint32_t flags) {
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
    mSendingTransaction = true;
    auto response = waitForResponse();
    mSendingTransaction = false;
    return response;
}

void ThreadContext::freeBuffer(const char *buffer) {
    const char *base =
        static_cast<const char *>(ProcessState::instance().getBase());
    struct minib_free_buffer fb{ static_cast<uintptr_t>(buffer - base) };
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
    int fd = ProcessState::instance().getFd();
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    if (ioctl(fd, MINIB_SET_CTX_MANAGER, &obj_ref) < 0)
        return false;
    return true;
}

void ThreadContext::enterThreadPool() {
    mLooper = true;
    addWriteBuffer(MBC_ENTER_LOOPER, nullptr, 0);
    while (mLooper) {
        if (talkWithDriver())
            break;

        auto cmd = mIn.readCommand();
        if (!cmd)
            continue;

        executeCommand(*cmd);
    }
}

void ThreadContext::exitThreadPool() {
    mLooper = false;
    addWriteBuffer(MBC_EXIT_LOOPER, nullptr, 0);
    flushCommandsIfNeeded();
}

ThreadContext::ThreadContext()
    : mOut(MINIB_DEFAULT_WRITE_READ_SIZE), mIn(MINIB_DEFAULT_WRITE_READ_SIZE) {
}

void ThreadContext::flushCommands() {
    talkWithDriver(false);
}

void ThreadContext::flushCommandsIfNeeded() {
    if (!mLooper && !mSendingTransaction)
        flushCommands();
}

bool ThreadContext::addWriteBuffer(std::uint32_t cmd, void *buffer,
                                   std::size_t size) {
    if (!mOut.canWrite(sizeof(cmd) + size))
        return false;

    mOut.writeCommand(cmd);
    if (size)
        mOut.write(buffer, size);

    return true;
}

std::shared_ptr<const Parcel> ThreadContext::waitForResponse(bool waitForReply) {
    std::optional<std::uint32_t> cmd;
    struct minib_transaction_data td;

    while (true) {
        if (talkWithDriver())
            return nullptr;

        cmd = mIn.readCommand();
        if (!cmd)
            continue;

        switch (*cmd) {
        case MBR_TRANSACTION_COMPLETE: {
            if (!waitForReply)
                return nullptr;
            break;
        }
        case MBR_REPLY: {
            if (mIn.read(&td, sizeof(td)) != sizeof(td))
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
    int fd = ProcessState::instance().getFd();
    struct minib_write_read wr = {
        .write_size = (__u32)mOut.getSize(),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(std::uintptr_t)mOut.getBuffer(),
        .read_size = (__u32)mIn.getCapacity(),
        .read_consumed = 0,
        .read_buffer = (__aligned_u64)(std::uintptr_t)mIn.getBuffer(),
    };

    if (!doReceive || mIn.getSize())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    mOut.setEndPosition(0);
    mIn.setEndPosition(0);

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        return -errno;

    mIn.setEndPosition(wr.read_consumed);
    return 0;
}

void ThreadContext::executeCommand(std::uint32_t cmd) {
    // TODO fatal on unknown command or incomplete command.
    ProcessState &processState = ProcessState::instance();
    std::uint32_t cmdSize = _IOC_SIZE(cmd);

    if (!mIn.canRead(cmdSize))
        return;

    switch (cmd) {
    case MBR_TRANSACTION: {
        struct minib_transaction_data td;
        if (mIn.read(&td, sizeof(td)) != sizeof(td))
            return;
        auto binder = Binder::at({ td.target.ref, td.target.type });
        if (!binder)
            return;
        mCallingPid = td.sender_pid;
        mCallingEuid = td.sender_euid;
        auto data = createIpcParcel(td);
        auto reply = binder->transact(td.code, data, td.flags);
        if (!replyTransaction(reply))
            return;
        mCallingPid = std::nullopt;
        mCallingEuid = std::nullopt;
        break;
    }
    case MBR_ACQUIRE: {
        struct minib_object_ref ref;
        if (mIn.read(&ref, sizeof(ref)) != sizeof(ref))
            return;
        auto binder = Binder::at({ ref.ref, ref.type });
        if (!binder)
            return;
        processState.hold(binder);
        if (!addWriteBuffer(MBC_ACQUIRE_DONE, &ref, sizeof(ref))) {
            processState.unhold(binder);
            return;
        }
        break;
    }
    case MBR_RELEASE: {
        struct minib_object_ref ref;
        if (mIn.read(&ref, sizeof(ref)) != sizeof(ref))
            return;
        auto binder = Binder::at({ ref.ref, ref.type });
        if (!binder)
            return;
        processState.unhold(binder);
        break;
    }
    default: {
        break;
    }
    }
}

bool ThreadContext::replyTransaction(std::shared_ptr<const Parcel> reply) {
    struct minib_transaction_data td;
    bool emptyReply = reply == nullptr || reply->getSize() == 0;

    std::memset(&td, 0, sizeof(td));

    if (!emptyReply) {
        td.buffer = reinterpret_cast<std::uintptr_t>(reply->getBuffer());
        td.size = reply->getSize();
        td.offsets = reinterpret_cast<std::uintptr_t>(reply->getOffsets());
        td.nr_offsets = reply->getOffsetsSize();
    }

    if (!addWriteBuffer(MBC_REPLY, &td, sizeof(td)))
        return false;
    waitForResponse(false);
    if (mError)
        return false;
    return true;
}

void ThreadContext::loadErrorReason() {
    int fd = ProcessState::instance().getFd();
    int err = 0;
    mError = 0;
    if (ioctl(fd, MINIB_GET_EXTENDED_ERROR, &err) < 0)
        return;
    mError = err;
}

} // namespace minibinder
