#include "ThreadContext.h"

#include "ProcessState.h"

#include <uapi/minibinder.h>

#include <sys/ioctl.h>
#include <limits.h>

using namespace minibinder;

std::shared_ptr<Parcel> ThreadContext::transact(Binder::Ref ref, std::uint32_t code,
                                                std::shared_ptr<const Parcel> data,
                                                std::uint32_t flags) {
    struct minib_transaction_data td;

    memset(&td, 0, sizeof(td));
    td.target.ref = (__aligned_u64)ref.ref;
    td.target.type = (__u32)ref.type;
    td.code = (__u32)code, td.flags = (__u32)flags;
    td.buffer = (__aligned_u64)(std::uintptr_t)data->getBuffer();
    td.size = (__aligned_u64)data->getSize();
    td.offsets = (__aligned_u64)(std::uintptr_t)data->getOffsets();
    td.nr_offsets = (__aligned_u64)data->getOffsetsSize();

    if (!addWriteBuffer(MBC_TRANSACTION, &td, sizeof(td)))
        return nullptr;
    return waitForResponse();
}

bool ThreadContext::addWriteBuffer(std::uint32_t cmd, void *buffer,
                                   std::size_t size) {
    if (!out.canWrite(sizeof(cmd) + size))
        return false;

    out.writeCommand(cmd);
    if (size) {
        out.write(buffer, size);
    }

    return true;
}

std::shared_ptr<Parcel> ThreadContext::waitForResponse() {
    std::optional<std::uint32_t> cmdOpt;
    struct minib_transaction_data td;
    std::uint32_t cmd;

    while (true) {
        if (talkWithDriver())
            return nullptr;

        cmdOpt = in.readCommand();
        if (!cmdOpt.has_value())
            continue;

        cmd = cmdOpt.value();
        switch (cmd) {
        case MBR_TRANSACTION_COMPLETE: {
            break;
        }
        case MBR_REPLY: {
            if (in.read(&td, sizeof(td)) != sizeof(td))
                return nullptr; // TODO fatal error.
            return Parcel::fromIPC((void *)td.buffer, (std::uint32_t)td.size,
                                   (std::uint32_t *)td.offsets,
                                   (std::uint32_t)td.nr_offsets);
        }
        case MBR_FAILED_REPLY: {
            return nullptr;
        }
        default: {
            executeCommand(cmd);
            break;
        }
        }
    }
}

int ThreadContext::talkWithDriver(bool doReceive) {
    int fd = ProcessState::instance().getFd();
    struct minib_write_read wr = {
        .write_size = (__u32)out.bytesLeft(),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(std::uintptr_t)out.getBuffer(),
        .read_size = (__u32)in.getSize(),
        .read_consumed = 0,
        .read_buffer = (__aligned_u64)(std::uintptr_t)in.getBuffer(),
    };

    if (!doReceive || in.bytesLeft())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    out.clear();
    in.clear();

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        return -errno;

    in.setBytesLeft(wr.read_consumed);
    return 0;
}

void ThreadContext::executeCommand(std::uint32_t cmd) {
    // TODO fatal on unknown command or incomplete command.
    std::uint32_t cmdSize = _IOC_SIZE(cmd);
    if (!in.canRead(cmdSize))
        return;
    switch (cmd) {
    case MBR_TRANSACTION: {
        struct minib_transaction_data td;
        if (in.read(&td, sizeof(td)) != sizeof(td))
            return;
        std::shared_ptr<Binder> binder =
            Binder::at({ td.target.ref, td.target.type });
        if (!binder)
            return;
        auto data = Parcel::fromIPC((void *)td.buffer, (std::uint32_t)td.size,
                                    (std::uint32_t *)td.offsets,
                                    (std::uint32_t)td.nr_offsets);
        auto reply = binder->transact(td.code, data, td.flags);
        break;
    }
    case MBR_ACQUIRE: {
        struct minib_object_ref ref;
        if (in.read(&ref, sizeof(ref)) != sizeof(ref))
            return;
        ProcessState::instance().hold(Binder::at({ ref.ref, ref.type }));
        break;
    }
    case MBR_RELEASE: {
        struct minib_object_ref ref;
        if (in.read(&ref, sizeof(ref)) != sizeof(ref))
            return;
        ProcessState::instance().unhold(Binder::at({ ref.ref, ref.type }));
        break;
    }
    default: {
        break;
    }
    }
}
