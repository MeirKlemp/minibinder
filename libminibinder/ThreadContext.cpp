#include "ThreadContext.h"

#include "ProcessState.h"

#include <uapi/minibinder.h>

#include <sys/ioctl.h>
#include <limits.h>

using namespace minibinder;

std::shared_ptr<Parcel> ThreadContext::transact(BinderRef ref, uint32_t code,
                                                std::shared_ptr<const Parcel> data,
                                                uint32_t flags) {
    struct minib_transaction_data td;

    memset(&td, 0, sizeof(td));
    td.target.ref = (__aligned_u64)ref.ref;
    td.target.type = (__u32)ref.type;
    td.code = (__u32)code, td.flags = (__u32)flags;
    td.buffer = (__aligned_u64)(uintptr_t)data->getBuffer();
    td.size = (__aligned_u64)data->getSize();
    td.offsets = (__aligned_u64)(uintptr_t)data->getOffsets();
    td.nr_offsets = (__aligned_u64)data->getOffsetsSize();

    if (!addWriteBuffer(MBC_TRANSACTION, &td, sizeof(td)))
        return nullptr;
    return waitForResponse();
}

bool ThreadContext::addWriteBuffer(uint32_t cmd, void *buffer, size_t size) {
    if (!write.canWrite(sizeof(cmd) + size))
        return false;

    write.writeCommand(cmd);
    if (size) {
        write.write(buffer, size);
    }

    return true;
}

std::shared_ptr<Parcel> ThreadContext::waitForResponse() {
    std::optional<uint32_t> cmdOpt;
    struct minib_transaction_data td;
    uint32_t cmd;

    while (true) {
        if (talkWithDriver())
            return nullptr;

        cmdOpt = read.readCommand();
        if (!cmdOpt.has_value())
            continue;

        cmd = cmdOpt.value();
        switch (cmd) {
        case MBR_TRANSACTION_COMPLETE: {
            break;
        }
        case MBR_REPLY: {
            if (read.read(&td, sizeof(td)) != sizeof(td))
                return nullptr; // TODO fatal error.
            return std::make_shared(
                Parcel(td.buffer, td.size, td.offsets, td.nr_offsets, freeBuffer));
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
        .write_size = (__u32)write.bytesLeft(),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)write.getBuffer(),
        .read_size = (__u32)read.getSize(),
        .read_consumed = 0,
        .read_buffer = (__aligned_u64)(uintptr_t)read.getBuffer(),
    };

    if (!doReceive || read.bytesLeft())
        wr.read_size = 0;
    if (!wr.write_size && !wr.read_size)
        return 0;

    write.clear();
    read.clear();

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        return -errno;

    read.setBytesLeft(wr.read_consumed);
    return 0;
}

void ThreadContext::executeCommand(uint32_t cmd) {
    // TODO fatal on unknown command or incomplete command.
    uint32_t cmdSize;

    cmdSize = _IOC_SIZE(cmd);
    if (!read.canRead(cmdSize))
        return;
    switch (cmd) {
    case MBR_TRANSACTION: {
        break;
    }
    case MBR_ACQUIRE: {
        break;
    }
    case MBR_RELEASE: {
        break;
    }
    default: {
        break;
    }
    }
}
