#include <minibinder/ThreadContext.h>

#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>
#include <minibinder/ProcessState.h>

#include <uapi/minibinder.h>

#include <algorithm>
#include <climits>
#include <cerrno>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace minibinder {

struct ThreadContext::Impl {
    Parcel out = Parcel(MINIB_DEFAULT_WRITE_READ_SIZE);
    Parcel in = Parcel(MINIB_DEFAULT_WRITE_READ_SIZE);

    bool looper = false;
    bool sendingTransaction = false;
    pid_t callingPid = getpid();
    uid_t callingUid = getuid();

    ~Impl() {
        if (ProcessState::isOpen())
            ProcessState::ioctl(MINIB_THREAD_EXIT);
    }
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
    struct minib_free_buffer fb{ static_cast<uintptr_t>(buffer -
                                                        ProcessState::base()) };
    writeCommand(MBC_FREE_BUFFER, &fb, sizeof(fb));
}

void ThreadContext::acquireBinder(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    writeCommand(MBC_ACQUIRE, &obj_ref, sizeof(obj_ref));
}

void ThreadContext::releaseBinder(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    writeCommand(MBC_RELEASE, &obj_ref, sizeof(obj_ref));
}

std::int32_t ThreadContext::setContextManager(BinderRef ref) {
    struct minib_object_ref obj_ref{ ref.ref, ref.type, 0 };
    return -ProcessState::ioctl(MINIB_SET_CTX_MANAGER, &obj_ref);
}

void ThreadContext::enterThreadPool() {
    Impl &s = impl();
    std::int32_t error = 0;
    // Set looper only after writing ENTER_LOOPER so it will flush now.
    // So it won't race with requestStop().
    writeCommand(MBC_ENTER_LOOPER, nullptr, 0);
    s.looper = true;
    while (s.looper && (s.in.dataAvailable() || !ProcessState::isStopping())) {
        if ((error = talkWithDriver()))
            throw std::system_error(-error, std::generic_category(),
                                    "looper talkWithDriver");

        auto cmd = s.in.readUint32();
        if (!cmd)
            continue;

        executeCommand(*cmd);
    }

    if (s.looper)
        exitThreadPool();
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

    if (s.out.size() + sizeof(cmd) + size > MINIB_MAX_WRITE_READ_SIZE)
        flushCommands();

    s.out.writeUint32(cmd);
    if (size) {
        std::uint8_t *dest = s.out.writeInplace(size);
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

        auto cmd = s.in.readUint32();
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
            const uint8_t *src = s.in.readInplace(sizeof(td));
            if (!src)
                throw std::runtime_error("MBR_REPLY command payload is null");
            std::memcpy(&td, src, sizeof(td));

            try {
                return createIpcParcel(td);
            } catch (const std::invalid_argument &) {
                error = -EINVAL;
            }
            break;
        }
        case MBR_DEAD_REPLY:
        case MBR_FAILED_REPLY: {
            error = loadErrorReason();
            if (!error) {
                if (*cmd == MBR_DEAD_REPLY)
                    error = -ESRCH;
                else
                    error = -EIO;
            }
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
    struct minib_write_read wr = {
        .write_size = s.out.size(),
        .write_consumed = 0,
        .write_buffer = reinterpret_cast<std::uintptr_t>(s.out.data()),
        .read_size = s.in.capacity(),
        .read_consumed = 0,
        .read_buffer = reinterpret_cast<std::uintptr_t>(s.in.data()),
    };

    if (!doReceive || s.in.dataAvailable())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    std::int32_t error = ProcessState::ioctl(MINIB_WRITE_READ, &wr);

    // On error, the driver stopped at a command it refused. Drop it too, otherwise
    // it would fail every call from now on.
    std::uint32_t consumed = wr.write_consumed;
    if (error && consumed < s.out.size()) {
        std::uint32_t badCmd;
        std::memcpy(&badCmd, s.out.data() + consumed, sizeof(badCmd));
        consumed += sizeof(badCmd) + _IOC_SIZE(badCmd);
    }

    std::vector<std::uint8_t> rest(s.out.data() + consumed,
                                   s.out.data() + s.out.size());
    s.out.setSize(0);
    std::ranges::copy(rest, s.out.writeInplace(rest.size()));

    if (error)
        return error;

    if (wr.read_size) {
        s.in.setDataPosition(0);
        s.in.setSize(wr.read_consumed);
    }
    return 0;
}

void ThreadContext::executeCommand(std::uint32_t cmd) {
    Impl &s = impl();
    std::uint32_t cmdSize = _IOC_SIZE(cmd);

    if (s.in.dataAvailable() < cmdSize)
        throw std::runtime_error("Not enough data available for the command");

    switch (cmd) {
    case MBR_TRANSACTION: {
        struct minib_transaction_data td;
        const uint8_t *src = s.in.readInplace(sizeof(td));
        std::memcpy(&td, src, sizeof(td));

        auto binder = Binder::at({ td.target.ref, td.target.type });
        if (!binder)
            throw std::runtime_error("MINIB_TRANSACTION on unknown binder");

        pid_t origCallingPid = s.callingPid;
        uid_t origCallingUid = s.callingUid;
        s.callingPid = td.sender_pid;
        s.callingUid = td.sender_euid;

        std::unique_ptr<Parcel> reply;
        try {
            auto data = createIpcParcel(td);
            reply = binder->transact(td.code, std::move(data), td.flags);
        } catch (const std::invalid_argument &) {
            reply = std::make_unique<Parcel>();
            reply->setError(-EINVAL);
        } catch (...) {
            // We don't want to crash the service if a transact throws.
            reply = std::make_unique<Parcel>();
            reply->setError(-EIO);
        }

        std::int32_t error = replyTransaction(std::move(reply));

        s.callingPid = origCallingPid;
        s.callingUid = origCallingUid;

        if (error)
            throw std::system_error(-error, std::generic_category(),
                                    "replyTransaction error");
        break;
    }
    case MBR_ACQUIRE: {
        struct minib_object_ref ref;
        const uint8_t *src = s.in.readInplace(sizeof(ref));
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
        const uint8_t *src = s.in.readInplace(sizeof(ref));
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

std::int32_t ThreadContext::replyTransaction(std::unique_ptr<Parcel> reply) {
    struct minib_transaction_data td;
    std::memset(&td, 0, sizeof(td));

    if (reply) {
        if (reply->error())
            td.buffer = reply->error();
        else if (reply->size()) {
            td.buffer = reinterpret_cast<std::uintptr_t>(reply->data());
            td.size = reply->size();
            td.offsets = reinterpret_cast<std::uintptr_t>(reply->offsets());
            td.nr_offsets = reply->offsetsSize();
        }
    }

    writeCommand(MBC_REPLY, &td, sizeof(td));
    auto errorParcel = waitForResponse(/* onlyConfirm = */ true);
    if (errorParcel)
        return errorParcel->error();
    return 0;
}

std::int32_t ThreadContext::loadErrorReason() {
    std::int32_t error = 0;
    int ret = ProcessState::ioctl(MINIB_GET_EXTENDED_ERROR, &error);
    if (ret < 0)
        throw std::system_error(-ret, std::generic_category(),
                                "ioctl MINIB_GET_EXTENDED_ERROR");
    return error;
}

} // namespace minibinder
