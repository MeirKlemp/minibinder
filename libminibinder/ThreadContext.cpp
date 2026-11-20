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
    if (size > UINT_MAX - sizeof(cmd))
        return false;
    if (size + sizeof(cmd) > writeSize - bytesToWrite)
        return false;

    memcpy(write + bytesToWrite, &cmd, sizeof(cmd));
    bytesToWrite += sizeof(cmd);
    if (size) {
        memcpy(write + bytesToWrite, buffer, size);
        bytesToWrite += size;
    }

    return true;
}

std::shared_ptr<Parcel> ThreadContext::waitForResponse() {
    while (true) {
        talkWithDriver();
    }
}

void ThreadContext::talkWithDriver() {
    int fd = ProcessState::instance().getFd();
    struct minib_write_read wr = {
        .write_size = (__u32)bytesToWrite,
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)write,
        .read_size = readSize,
        .read_consumed = bytesToRead,
        .read_buffer = (__aligned_u64)(uintptr_t)read,
    };

    if (ioctl(fd, MINIB_WRITE_READ, &wr) < 0)
        // TODO handle different errors.
        return;
    bytesToRead = wr.read_consumed;
}

void ThreadContext::handleReadBuffer() {
    // TODO fatal on unknown command or incomplete command.
    uint32_t cmd, cmdSize;
    char *ptr = read;

    while (bytesToRead) {
        if (sizeof(cmd) > bytesToRead)
            break;
        memcpy(&cmd, ptr, sizeof(cmd));
        if (_IOC_TYPE(cmd) != MINIB_READ_MAGIC)
            break;
        cmdSize = _IOC_SIZE(cmd);
        if (sizeof(cmd) + cmdSize > bytesToRead)
            break;
        switch (cmd) {
        case MBR_TRANSACTION: {
            break;
        }
        case MBR_REPLY: {
            break;
        }
        case MBR_ACQUIRE: {
            break;
        }
        case MBR_RELEASE: {
            break;
        }
        case MBR_TRANSACTION_COMPLETE: {
            break;
        }
        case MBR_FAILED_REPLY: {
            break;
        }
        default: {
            bytesToRead = 0;
            return;
        }
        }
        ptr += sizeof(cmd) + cmdSize;
        bytesToRead -= sizeof(cmd) + cmdSize;
    }
    bytesToRead = 0;
}
