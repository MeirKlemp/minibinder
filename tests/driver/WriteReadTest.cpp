#include "Fixtures.h"

#include <csignal>
#include <pthread.h>

namespace {

const std::uint32_t BAD_COMMAND = _IO(MINIB_WRITE_MAGIC, 99);
const std::uint32_t ENTER_LOOPER = MBC_ENTER_LOOPER;

minib_write_read writing(const void *buffer, std::uint32_t size) {
    minib_write_read wr = {};
    wr.write_buffer = address(buffer);
    wr.write_size = size;
    return wr;
}

// Becomes the context manager without answering the MBR_ACQUIRE. One
// MBC_ACQUIRE_DONE succeeds from here, and another fails with EINVAL, which shows
// how many times it ran.
void acquireManager(const Device &device) {
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    expectNext(device, MBR_ACQUIRE, MANAGER);
}

void expectAcquireDoneRan(const Device &device) {
    EXPECT_EQ(device.write(Commands().add(MBC_ACQUIRE_DONE, ptr(MANAGER))).error,
              EINVAL);
}

void expectAcquireDoneDidNotRun(const Device &device) {
    EXPECT_EQ(device.write(Commands().add(MBC_ACQUIRE_DONE, ptr(MANAGER))).error,
              0);
}

} // namespace

TEST(WriteRead, NothingToDo) {
    Device device(0);
    minib_write_read wr = {};
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), 0);
    EXPECT_EQ(wr.write_consumed, 0u);
    EXPECT_EQ(wr.read_consumed, 0u);
}

TEST(WriteRead, SizeZeroSkipsTheRead) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    IoResult result = device.write(Commands().add(MBC_ENTER_LOOPER));
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, 0u);
    expectNext(device, MBR_ACQUIRE, MANAGER);
}

TEST(Write, MaximumSizeIsAllowed) {
    Device device(0);
    Commands commands;
    while (commands.bytes.size() < MINIB_MAX_WRITE_READ_SIZE)
        commands.add(MBC_EXIT_LOOPER);
    ASSERT_EQ(commands.bytes.size(), std::size_t{ MINIB_MAX_WRITE_READ_SIZE });
    write(device, commands);
}

TEST(Write, OverMaximumSizeDoesNothing) {
    Device device(0);
    acquireManager(device);
    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    commands.bytes.resize(MINIB_MAX_WRITE_READ_SIZE + 1);
    IoResult result = device.write(commands);
    EXPECT_EQ(result.error, EINVAL);
    EXPECT_EQ(result.writeConsumed, 0u);
    expectAcquireDoneDidNotRun(device);
}

TEST(Read, OverMaximumSizeDoesNothing) {
    Device device(0);
    acquireManager(device);
    IoResult result =
        device.writeRead(Commands().add(MBC_ACQUIRE_DONE, ptr(MANAGER)),
                         MINIB_MAX_WRITE_READ_SIZE + 1);
    EXPECT_EQ(result.error, EINVAL);
    EXPECT_EQ(result.writeConsumed, 0u);
    expectAcquireDoneDidNotRun(device);
}

TEST(Write, StartsAtWriteConsumed) {
    Device device(0);
    acquireManager(device);
    Commands commands;
    commands.add(BAD_COMMAND).add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    minib_write_read wr = writing(commands.bytes.data(), commands.bytes.size());
    wr.write_consumed = sizeof(BAD_COMMAND);
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), 0);
    EXPECT_EQ(wr.write_consumed, commands.bytes.size());
    expectAcquireDoneRan(device);
}

TEST(Write, DoesNothingWhenEverythingWasConsumed) {
    Device device(0);
    minib_write_read wr = writing(&BAD_COMMAND, sizeof(BAD_COMMAND));
    wr.write_consumed = sizeof(BAD_COMMAND);
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), 0);
    EXPECT_EQ(wr.write_consumed, sizeof(BAD_COMMAND));
}

TEST(Write, ConsumedBeyondTheSizeDoesNothing) {
    Device device(0);
    acquireManager(device);
    // Would run if the driver only looked at the end of the buffer.
    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    auto size = static_cast<std::uint32_t>(commands.bytes.size());
    for (std::uint32_t consumed :
         { size + 1, 0x7fffffffu, 0xfffffffcu, 0xffffffffu, 0u - size }) {
        minib_write_read wr = writing(commands.bytes.data(), size);
        wr.write_consumed = consumed;
        EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), EINVAL) << consumed;
        EXPECT_EQ(wr.write_consumed, consumed);
    }
    expectAcquireDoneDidNotRun(device);
}

TEST(Write, LeftoverBytesFailWithEINVAL) {
    for (std::size_t left : { 1, 2, 3 }) {
        Device device(0);
        acquireManager(device);
        Commands commands;
        commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
        std::size_t done = commands.bytes.size();
        commands.raw(&ENTER_LOOPER, left);
        IoResult result = device.writeRead(commands, 1024);
        EXPECT_EQ(result.error, EINVAL) << left;
        EXPECT_EQ(result.writeConsumed, done) << left;
        EXPECT_EQ(result.readConsumed, 0u) << left;
        expectAcquireDoneRan(device);
    }
}

TEST(Write, UnknownCommandFailsWithENOTTY) {
    Device device(0);
    for (std::uint32_t cmd : { BAD_COMMAND, 0u, 0xffffffffu,
                               std::uint32_t{ MBR_TRANSACTION_COMPLETE } }) {
        IoResult result = device.write(Commands().add(cmd));
        EXPECT_EQ(result.error, ENOTTY) << cmd;
        EXPECT_EQ(result.writeConsumed, 0u) << cmd;
    }
}

TEST(Write, CommandsBeforeARefusedOneStayDone) {
    Device device(0);
    acquireManager(device);
    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    std::size_t done = commands.bytes.size();
    commands.add(BAD_COMMAND);
    IoResult result = device.write(commands);
    EXPECT_EQ(result.error, ENOTTY);
    EXPECT_EQ(result.writeConsumed, done);
    expectAcquireDoneRan(device);
}

TEST(Write, CommandsAfterARefusedOneDoNotRun) {
    Device device(0);
    acquireManager(device);
    IoResult result = device.write(
        Commands().add(BAD_COMMAND).add(MBC_ACQUIRE_DONE, ptr(MANAGER)));
    EXPECT_EQ(result.error, ENOTTY);
    EXPECT_EQ(result.writeConsumed, 0u);
    expectAcquireDoneDidNotRun(device);
}

TEST(Write, NothingIsReadWhenACommandIsRefused) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    IoResult result =
        device.writeRead(Commands().add(MBC_ENTER_LOOPER).add(BAD_COMMAND), 1024);
    EXPECT_EQ(result.error, ENOTTY);
    EXPECT_EQ(result.writeConsumed, sizeof(std::uint32_t));
    EXPECT_EQ(result.readConsumed, 0u);
    expectNext(device, MBR_ACQUIRE, MANAGER);
}

TEST(Write, TruncatedStructFailsWithEINVAL) {
    Device device(0);
    for (std::uint32_t cmd : { MBC_TRANSACTION, MBC_REPLY, MBC_FREE_BUFFER,
                               MBC_ACQUIRE, MBC_ACQUIRE_DONE, MBC_RELEASE }) {
        std::vector<std::uint8_t> arg(_IOC_SIZE(cmd));
        for (std::size_t size : { std::size_t{ 0 }, arg.size() - 1 }) {
            IoResult result = device.write(
                Commands().add(MBC_EXIT_LOOPER).add(cmd).raw(arg.data(), size));
            EXPECT_EQ(result.error, EINVAL) << _IOC_NR(cmd) << " with " << size;
            EXPECT_EQ(result.writeConsumed, sizeof(std::uint32_t)) << _IOC_NR(cmd);
        }
    }
}

TEST(Write, UnreadableBufferFailsWithEFAULT) {
    Device device(0);
    GuardedPage page;
    minib_write_read wr = writing(page.end(), 4);
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), EFAULT);
    EXPECT_EQ(wr.write_consumed, 0u);
    wr = writing(nullptr, 4);
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), EFAULT);
    EXPECT_EQ(wr.write_consumed, 0u);
}

TEST(Write, CommandsBeforeAnUnreadableOneStayDone) {
    Device device(0);
    acquireManager(device);
    GuardedPage page;
    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    std::uint32_t done = commands.bytes.size();
    std::uint8_t *start = page.end() - done;
    std::memcpy(start, commands.bytes.data(), done);
    minib_write_read wr = writing(start, done + 4);
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), EFAULT);
    EXPECT_EQ(wr.write_consumed, done);
    expectAcquireDoneRan(device);
}

TEST(Write, UnreadableStructFailsWithEFAULT) {
    Device device(0);
    GuardedPage page;
    std::uint32_t cmd = MBC_ACQUIRE;
    std::uint8_t *start = page.end() - sizeof(cmd);
    std::memcpy(start, &cmd, sizeof(cmd));
    minib_write_read wr = writing(start, OBJECT_SIZE);
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), EFAULT);
    EXPECT_EQ(wr.write_consumed, 0u);
}

TEST(Write, StopsAfterATransactionThatCannotBeSent) {
    Device device(0);
    acquireManager(device);
    Commands done;
    done.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    Commands commands;
    commands.add(MBC_TRANSACTION, transaction(handle(1234), 0));
    commands.raw(done.bytes.data(), done.bytes.size());

    IoResult result = device.write(commands);
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.writeConsumed, TRANSACTION_SIZE);
    // Nothing more is written before the error is read.
    EXPECT_EQ(device.write(done).writeConsumed, 0u);
    expectError(device, MBR_FAILED_REPLY, EINVAL);
    write(device, done);
}

TEST(Write, StopsAfterAReplyThatCannotBeSent) {
    Device device(0);
    acquireManager(device);
    Commands done;
    done.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    Commands commands;
    commands.add(MBC_REPLY, transaction({}, 0));
    commands.raw(done.bytes.data(), done.bytes.size());

    IoResult result = device.write(commands);
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.writeConsumed, TRANSACTION_SIZE);
    EXPECT_EQ(device.write(done).writeConsumed, 0u);
    expectError(device, MBR_FAILED_REPLY, EINVAL);
    write(device, done);
}

TEST(WriteRead, CanReadTheErrorOfItsOwnTransaction) {
    Device device(0);
    IoResult result = device.writeRead(
        Commands().add(MBC_TRANSACTION, transaction(handle(0), 0)), 1024);
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.writeConsumed, TRANSACTION_SIZE);
    EXPECT_EQ(result.readConsumed, sizeof(std::uint32_t));
    ASSERT_EQ(result.events.size(), 1u);
    EXPECT_EQ(eventName(result.events[0].cmd), "MBR_DEAD_REPLY");
}

TEST(Read, BlocksUntilThereIsSomething) {
    Device device(0);
    EXPECT_EQ(device.read(1024, QUIET_MS).error, ETIMEDOUT);
}

TEST(Read, WakesUpForATransaction) {
    Manager service([](Device &device, Channel &channel) {
        std::atomic<pid_t> tid = 0;
        Thread looper([&] {
            write(device, MBC_ENTER_LOOPER);
            tid = gettid();
            expectNext(device, MBR_TRANSACTION);
            reply(device);
        });
        write(device, MBC_EXIT_LOOPER);
        waitUntilAsleep(tid);
        channel.send();
    });
    service.receive();
    Device device;
    callAndWait(device, transaction(handle(0), 0));
}

TEST(Read, ConsumedIsTheNumberOfBytes) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    IoResult result = readSome(device);
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, OBJECT_SIZE);
}

TEST(Read, TooSmallBufferFailsWithENOSPCAndKeepsTheCommand) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    for (std::uint32_t size : { 4u, OBJECT_SIZE - 1 }) {
        IoResult result = readSome(device, size);
        EXPECT_EQ(result.error, ENOSPC) << size;
        EXPECT_EQ(result.readConsumed, 0u) << size;
    }
    IoResult result = readSome(device, OBJECT_SIZE);
    ASSERT_EQ(result.error, 0);
    ASSERT_EQ(result.events.size(), 1u);
    EXPECT_EQ(eventName(result.events[0].cmd), "MBR_ACQUIRE");
    expectObject(result.events[0].object, ptr(MANAGER));
}

TEST(Read, TransactionStaysQueuedWhenItDoesNotFit) {
    Manager service([](Device &device, Channel &channel) {
        EXPECT_EQ(readSome(device, TRANSACTION_SIZE - 1).error, ENOSPC);
        IoResult result = readSome(device, TRANSACTION_SIZE);
        ASSERT_EQ(result.error, 0);
        ASSERT_EQ(result.events.size(), 1u);
        ASSERT_EQ(eventName(result.events[0].cmd), "MBR_TRANSACTION");
        EXPECT_EQ(device.payload(result.events[0].transaction), pattern(10));
        freeBuffer(device, result.events[0]);
        // Until the client read its complete alone.
        channel.receive();
        auto data = pattern(20);
        reply(device, transaction({}, 0, data));
    });
    Device device;
    auto data = pattern(10);
    call(device, transaction(handle(0), 0, data));
    service.send();
    EXPECT_EQ(readSome(device, TRANSACTION_SIZE - 1).error, ENOSPC);
    IoResult result = readSome(device, TRANSACTION_SIZE);
    ASSERT_EQ(result.error, 0);
    ASSERT_EQ(result.events.size(), 1u);
    ASSERT_EQ(eventName(result.events[0].cmd), "MBR_REPLY");
    EXPECT_EQ(device.payload(result.events[0].transaction), pattern(20));
}

TEST(Read, ReturnsWhatFits) {
    Manager service([](Device &, Channel &) {});
    Device device;
    Payload payload({ ptr(OBJECT) });
    write(device, Commands().add(MBC_TRANSACTION, carrying(handle(0), 0, payload)));
    // The MBR_ACQUIRE fits, and the MBR_TRANSACTION_COMPLETE after it doesn't.
    IoResult result = readSome(device, OBJECT_SIZE + 3);
    EXPECT_EQ(result.error, 0);
    EXPECT_EQ(result.readConsumed, OBJECT_SIZE);
    ASSERT_EQ(result.events.size(), 1u);
    EXPECT_EQ(eventName(result.events[0].cmd), "MBR_ACQUIRE");
    result = readSome(device, 4);
    EXPECT_EQ(result.error, 0);
    ASSERT_EQ(result.events.size(), 1u);
    EXPECT_EQ(eventName(result.events[0].cmd), "MBR_TRANSACTION_COMPLETE");
}

TEST(Read, TransactionIsTheLastInItsRead) {
    auto client = [](Device &device, Channel &channel) {
        channel.receive();
        call(device, transaction(handle(0), 0));
        channel.send();
        expectNext(device, MBR_REPLY);
    };
    Peer first(client);
    Peer second(client);
    Device device;
    becomeManager(device);
    first.send();
    second.send();
    first.receive();
    second.receive();
    // Both transactions are queued now.
    int transactions = 0;
    int completes = 0;
    while (transactions < 2 || completes < 2) {
        IoResult result = readSome(device);
        ASSERT_EQ(result.error, 0);
        for (std::size_t i = 0; i < result.events.size(); i++) {
            std::uint32_t cmd = result.events[i].cmd;
            if (cmd == MBR_TRANSACTION) {
                EXPECT_EQ(i, result.events.size() - 1);
                transactions++;
                write(device, Commands().add(MBC_REPLY, transaction({}, 0)));
            } else {
                ASSERT_EQ(eventName(cmd), "MBR_TRANSACTION_COMPLETE");
                completes++;
            }
        }
    }
}

// The error of a call that comes while the reply is still unread.
TEST(Read, ReplyIsTheLastInItsRead) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        reply(device);
        channel.send();
    });
    Device device;
    call(device, transaction(handle(0), 0));
    service.receive();
    write(device, Commands().add(MBC_TRANSACTION, transaction(handle(0), 0)));
    IoResult result = readSome(device);
    ASSERT_EQ(result.error, 0);
    ASSERT_EQ(result.events.size(), 1u);
    EXPECT_EQ(eventName(result.events[0].cmd), "MBR_REPLY");
    expectNext(device, MBR_FAILED_REPLY);
}

TEST(Read, SizeUnderFourFailsWithENOSPCWithoutBlocking) {
    Device device(0);
    for (std::uint32_t size : { 1u, 2u, 3u })
        EXPECT_EQ(device.read(size).error, ENOSPC) << size;
}

TEST(Read, SizeUnderFourFailsAlsoWithSomethingToRead) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    for (std::uint32_t size : { 1u, 2u, 3u })
        EXPECT_EQ(device.read(size).error, ENOSPC) << size;
    expectNext(device, MBR_ACQUIRE, MANAGER);
}

TEST(Read, SizeUnderFourStillWrites) {
    Device device(0);
    acquireManager(device);
    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    IoResult result = device.writeRead(commands, 2);
    EXPECT_EQ(result.error, ENOSPC);
    EXPECT_EQ(result.writeConsumed, commands.bytes.size());
    EXPECT_EQ(result.readConsumed, 0u);
    expectAcquireDoneRan(device);
}

TEST(Read, UnwritableBufferFailsWithEFAULT) {
    Device device(0);
    ASSERT_EQ(setContextManager(device, ptr(MANAGER)), 0);
    GuardedPage page;
    minib_write_read wr = {};
    wr.read_buffer = address(page.end());
    wr.read_size = MINIB_MAX_WRITE_READ_SIZE;
    EXPECT_EQ(device.ioctl(MINIB_WRITE_READ, &wr), EFAULT);
}

namespace {

std::atomic<int> gSignals;

// A signal arrives during a read of an ioctl that also wrote a command, which would
// fail if it ran again.
void interruptRead(int signalFlags) {
    struct sigaction action = {};
    action.sa_handler = [](int) { gSignals++; };
    action.sa_flags = signalFlags;
    ASSERT_EQ(sigaction(SIGUSR1, &action, nullptr), 0);

    Device device(0);
    acquireManager(device);
    std::atomic<pid_t> tid = 0;
    pthread_t self = pthread_self();
    Thread interrupter([&] {
        waitUntilAsleep(tid);
        pthread_kill(self, SIGUSR1);
        while (!gSignals)
            std::this_thread::yield();
        EXPECT_EQ(device.ioctl(MINIB_RETURN_FROM_LOOPER), 0);
    });

    Commands commands;
    commands.add(MBC_ACQUIRE_DONE, ptr(MANAGER));
    minib_write_read wr = writing(commands.bytes.data(), commands.bytes.size());
    std::uint8_t buffer[256];
    wr.read_buffer = address(buffer);
    wr.read_size = sizeof(buffer);
    tid = gettid();
    int error;
    do {
        error = device.ioctl(MINIB_WRITE_READ, &wr);
    } while (error == EINTR);
    EXPECT_EQ(error, 0);
    EXPECT_EQ(wr.write_consumed, commands.bytes.size());
}

} // namespace

TEST(Read, SignalDoesNotRepeatTheWrite) {
    interruptRead(0);
}

TEST(Read, RestartAfterASignalDoesNotRepeatTheWrite) {
    interruptRead(SA_RESTART);
}
