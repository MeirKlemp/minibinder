#include "Fixtures.h"

namespace {

Event callSelf(const Device &device, const minib_transaction_data &td) {
    call(device, td);
    return expectNext(device, MBR_TRANSACTION);
}

Event replySelf(const Device &device, const minib_transaction_data &td = {}) {
    reply(device, td);
    return expectNext(device, MBR_REPLY);
}

// A context manager that expects one transaction with code 99 and nothing before
// it.
void expectOnly99(Device &device, Channel &) {
    Event event = expectNext(device, MBR_TRANSACTION);
    EXPECT_EQ(event.transaction.code, 99u);
    reply(device);
}

void send99(const Device &device) {
    callAndWait(device, transaction(handle(0), 99));
}

} // namespace

TEST(Transaction, CallerReadsCompleteAndThenReply) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device);
    });
    Device device;
    write(device, Commands().add(MBC_TRANSACTION, transaction(handle(0), 0)));
    expectNext(device, MBR_TRANSACTION_COMPLETE);
    expectNothing(device);
    service.send();
    expectNext(device, MBR_REPLY);
    expectNothing(device);
}

TEST(Transaction, ReceiverGetsWhatWasSent) {
    Manager service([](Device &device, Channel &) {
        minib_transaction_data td = expectNext(device, MBR_TRANSACTION).transaction;
        expectObject(td.target, ptr(MANAGER));
        EXPECT_EQ(td.code, 0xfffffffeu);
        EXPECT_EQ(td.flags, 0xdeadbeefu);
        EXPECT_EQ(td.size, 33u);
        EXPECT_EQ(td.nr_offsets, 0u);
        EXPECT_EQ(device.payload(td), pattern(33));
        freeBuffer(device, td.buffer);
        reply(device);
    });
    Device device;
    auto data = pattern(33);
    minib_transaction_data td = transaction(handle(0), 0xfffffffe, data);
    td.flags = 0xdeadbeef;
    callAndWait(device, td);
}

TEST(Transaction, SenderIsFilledInByTheDriver) {
    Manager service([](Device &device, Channel &channel) {
        minib_transaction_data td = expectNext(device, MBR_TRANSACTION).transaction;
        EXPECT_EQ(td.sender_pid, channel.receive());
        EXPECT_EQ(td.sender_euid, 1234u);
        reply(device);
    });
    Process client(guarded([] {
        ASSERT_EQ(setresuid(0, 1234, 0), 0);
        Device device;
        minib_transaction_data td = transaction(handle(0), 0);
        td.sender_pid = 1;
        td.sender_euid = 0;
        callAndWait(device, td);
    }));
    service.send(client.pid());
}

TEST(Transaction, AnySizeArrivesAlignedAndIntact) {
    static constexpr std::size_t SIZES[] = { 1, 2, 3,    4,    5,     7,
                                             8, 9, 4095, 4097, 100001 };
    Manager service([](Device &device, Channel &) {
        std::vector<Event> events;
        for (std::size_t size : SIZES) {
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.size, size);
            EXPECT_EQ(event.transaction.buffer % 8, 0u);
            events.push_back(event);
            auto data = pattern(size, 2);
            reply(device, transaction({}, 0, data));
        }
        // None was freed, so all are still there.
        for (std::size_t i = 0; i < events.size(); i++)
            EXPECT_EQ(device.payload(events[i].transaction), pattern(SIZES[i], 1));
    });
    Device device;
    std::vector<Event> events;
    for (std::size_t size : SIZES) {
        auto data = pattern(size, 1);
        Event event = callAndWait(device, transaction(handle(0), 0, data));
        EXPECT_EQ(event.transaction.size, size);
        EXPECT_EQ(event.transaction.buffer % 8, 0u);
        events.push_back(event);
    }
    for (std::size_t i = 0; i < events.size(); i++)
        EXPECT_EQ(device.payload(events[i].transaction), pattern(SIZES[i], 2));
}

TEST(Transaction, EmptyOneCarriesTheBufferAsANumber) {
    static constexpr std::uint64_t number = 0xfedcba9876543210;
    Manager service(
        [](Device &device, Channel &) {
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.size, 0u);
            EXPECT_EQ(event.transaction.buffer, number);
            minib_transaction_data td = transaction({}, 0);
            td.buffer = ~number;
            reply(device, td);
        },
        0);
    Device device(0);
    minib_transaction_data td = transaction(handle(0), 0);
    td.buffer = number;
    Event event = callAndWait(device, td);
    EXPECT_EQ(event.transaction.size, 0u);
    EXPECT_EQ(event.transaction.buffer, ~number);
}

TEST(Transaction, OnlyLoopersReceiveIt) {
    Manager service([](Device &device, Channel &channel) {
        write(device, MBC_EXIT_LOOPER);
        channel.send();
        channel.receive();
        expectNothing(device);
        write(device, MBC_ENTER_LOOPER);
        expectNext(device, MBR_TRANSACTION);
        reply(device);
    });
    service.receive();
    Device device;
    call(device, transaction(handle(0), 0));
    service.send();
    expectNext(device, MBR_REPLY);
}

TEST(Transaction, AnotherLooperReceivesItWhileOneIsBusy) {
    auto client = [](Device &device, Channel &channel) {
        channel.receive();
        callAndWait(device, transaction(handle(0), 0));
    };
    Peer first(client);
    Peer second(client);
    Device device;
    becomeManager(device);
    Signal ready;
    Signal received;
    Signal finish;
    first.send();
    expectNext(device, MBR_TRANSACTION);
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        ready.send();
        expectNext(device, MBR_TRANSACTION);
        received.send();
        finish.wait();
        reply(device);
    });
    ready.wait();
    second.send();
    received.wait();
    reply(device);
    finish.send();
}

TEST(Transaction, CallingThreadReceivesCallsToItsOwnObject) {
    Device device;
    becomeManager(device);
    write(device, MBC_EXIT_LOOPER);
    Signal ready;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        ready.send();
        expectNothing(device);
    });
    ready.wait();
    auto data = pattern(50);
    Event event = callSelf(device, transaction(ptr(MANAGER), 5, data));
    expectObject(event.transaction.target, ptr(MANAGER));
    EXPECT_EQ(event.transaction.code, 5u);
    EXPECT_EQ(event.transaction.sender_pid, static_cast<std::uint32_t>(getpid()));
    EXPECT_EQ(device.payload(event.transaction), data);
    freeBuffer(device, event);
    event = replySelf(device, transaction({}, 6));
    EXPECT_EQ(event.transaction.code, 6u);
}

TEST(Transaction, ContextManagerCanCallHandleZero) {
    Device device;
    becomeManager(device);
    Event event = callSelf(device, transaction(handle(0), 5));
    expectObject(event.transaction.target, ptr(MANAGER));
    replySelf(device);
}

// The caller isn't a looper, and there is a looper that must not get the callback.
TEST(Transaction, CallbackGoesToTheWaitingThread) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        auto data = pattern(20);
        Event result =
            callAndWait(device, transaction(objectAt(device, event), 7, data));
        EXPECT_EQ(result.transaction.code, 8u);
        reply(device, transaction({}, 9));
    });
    Device device;
    Signal ready;
    Thread looper([&] {
        write(device, MBC_ENTER_LOOPER);
        ready.send();
        expectNothing(device);
    });
    ready.wait();
    sendObject(device, MBC_TRANSACTION, handle(0));
    Event event = expectNext(device, MBR_TRANSACTION);
    expectObject(event.transaction.target, ptr(OBJECT));
    EXPECT_EQ(event.transaction.code, 7u);
    EXPECT_EQ(device.payload(event.transaction), pattern(20));
    freeBuffer(device, event);
    reply(device, transaction({}, 8));
    EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 9u);
}

// A calls B, which calls C, which calls A.
TEST(Transaction, CallbackFromFurtherDownTheChainGoesToTheWaitingThread) {
    Manager b([](Device &device, Channel &) {
        minib_object_ref c = takeObject(device);
        Event event = expectNext(device, MBR_TRANSACTION);
        Payload payload({ objectAt(device, event) });
        EXPECT_EQ(callAndWait(device, carrying(c, 0, payload)).transaction.code,
                  2u);
        reply(device, transaction({}, 3));
    });
    Peer c([](Device &device, Channel &channel) {
        giveObject(device, 0x3000);
        write(device, MBC_ENTER_LOOPER);
        channel.send();
        Event event = expectNext(device, MBR_TRANSACTION);
        minib_object_ref a = objectAt(device, event);
        EXPECT_EQ(callAndWait(device, transaction(a, 0)).transaction.code, 1u);
        reply(device, transaction({}, 2));
    });
    c.receive();
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    Event event = expectNext(device, MBR_TRANSACTION);
    expectObject(event.transaction.target, ptr(OBJECT));
    reply(device, transaction({}, 1));
    EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 3u);
}

// Only calls of the same chain go to a thread that waits for a reply.
TEST(Transaction, UnrelatedCallDoesNotGoToAWaitingThread) {
    Peer owner([](Device &device, Channel &channel) {
        channel.receive();
        giveObject(device);
        write(device, MBC_ENTER_LOOPER);
        channel.send();
        expectNext(device, MBR_TRANSACTION);
        channel.send();
        channel.receive();
        reply(device);
    });
    Peer client([](Device &device, Channel &channel) {
        channel.receive();
        call(device, transaction(handle(0), 9));
        channel.send();
        expectNext(device, MBR_REPLY);
    });
    Device device;
    becomeManager(device);
    owner.send();
    minib_object_ref object = takeObject(device);
    owner.receive();
    call(device, transaction(object, 0));
    owner.receive();
    client.send();
    client.receive();
    expectNothing(device);
    owner.send();
    expectNext(device, MBR_REPLY);
    EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 9u);
    reply(device);
}

TEST(TransactionError, NoContextManager) {
    Device device;
    callFails(device, transaction(handle(0), 0), MBR_DEAD_REPLY, ESRCH);
    // No complete, only the error.
    expectNothing(device);
}

TEST(TransactionError, TargetProcessIsDead) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        replyObject(device);
    });
    Device device;
    minib_object_ref object = lookUp(device);
    service.stop();
    callFails(device, transaction(object, 0), MBR_DEAD_REPLY, ESRCH);
}

TEST(TransactionError, UnknownTarget) {
    Manager service(expectOnly99);
    Device device;
    callFails(device, transaction(handle(1234), 0), MBR_FAILED_REPLY, EINVAL);
    callFails(device, transaction(handle(~0ull), 0), MBR_FAILED_REPLY, EINVAL);
    callFails(device, transaction(handle(1ull << 32), 0), MBR_FAILED_REPLY, EINVAL);
    callFails(device, transaction(ptr(MANAGER), 0), MBR_FAILED_REPLY, EINVAL);
    callFails(device, transaction(ptr(0), 0), MBR_FAILED_REPLY, EINVAL);
    expectNothing(device);
    send99(device);
}

TEST(TransactionError, BadTargetType) {
    Manager service(expectOnly99);
    Device device;
    for (std::uint32_t type : { 2u, 0xffffffffu }) {
        minib_object_ref target = { .ref = 0, .type = type, .__pad = 0 };
        callFails(device, transaction(target, 0), MBR_FAILED_REPLY, EINVAL);
    }
    send99(device);
}

TEST(TransactionError, PayloadBiggerThanTheMapping) {
    Manager service(
        [](Device &device, Channel &) {
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.code, 2u);
            EXPECT_EQ(device.payload(event.transaction), pattern(4096));
            freeBuffer(device, event);
            reply(device);
        },
        4096);
    Device device;
    auto big = pattern(4097);
    callFails(device, transaction(handle(0), 1, big), MBR_FAILED_REPLY, EINVAL);
    auto fits = pattern(4096);
    callAndWait(device, transaction(handle(0), 2, fits));
}

TEST(TransactionError, OffsetsCountTowardTheMapping) {
    Manager service(
        [](Device &device, Channel &) {
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.size, 4092u);
            expectObject(objectAt(device, event), ptr(MANAGER));
            freeBuffer(device, event);
            reply(device);
        },
        4096);
    Device device;
    minib_object_ref object = handle(0);
    std::vector<std::uint32_t> offsets = { 0 };
    std::vector<std::uint8_t> data(4096);
    std::memcpy(&data[0], &object, sizeof(object));
    callFails(device, transaction(handle(0), 0, data, offsets), MBR_FAILED_REPLY,
              EINVAL);
    data.resize(4092);
    callAndWait(device, transaction(handle(0), 0, data, offsets));
}

TEST(TransactionError, PayloadOfOneMegabyteFits) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        EXPECT_TRUE(device.payload(event.transaction) == pattern(MAX_MAP_SIZE));
        freeBuffer(device, event);
        reply(device);
    });
    Device device;
    auto big = pattern(MAX_MAP_SIZE + 1);
    callFails(device, transaction(handle(0), 0, big), MBR_FAILED_REPLY, EINVAL);
    auto fits = pattern(MAX_MAP_SIZE);
    callAndWait(device, transaction(handle(0), 0, fits));
}

TEST(TransactionError, NoRoomInTheBufferRightNow) {
    Manager service(
        [](Device &device, Channel &channel) {
            Event event = expectNext(device, MBR_TRANSACTION);
            reply(device);
            channel.receive();
            freeBuffer(device, event);
            channel.send();
            event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.code, 3u);
            reply(device);
        },
        4096);
    Device device;
    auto data = pattern(3000);
    callAndWait(device, transaction(handle(0), 1, data));
    callFails(device, transaction(handle(0), 2, data), MBR_FAILED_REPLY, ENOSPC);
    service.send();
    service.receive();
    callAndWait(device, transaction(handle(0), 3, data));
}

TEST(TransactionError, UnreadablePayload) {
    Manager service(expectOnly99);
    Device device;
    GuardedPage page;
    minib_transaction_data td = transaction(handle(0), 0);
    td.size = 16;
    for (std::uint64_t buffer :
         { std::uint64_t{ 0 }, address(page.end()), address(page.end() - 8) }) {
        td.buffer = buffer;
        callFails(device, td, MBR_FAILED_REPLY, EFAULT);
    }
    expectNothing(device);
    send99(device);
}

TEST(TransactionError, UnreadableOffsets) {
    Manager service(expectOnly99);
    Device device;
    GuardedPage page;
    Payload payload({ handle(0), handle(0) });
    minib_transaction_data td = carrying(handle(0), 0, payload);
    std::uint32_t first = 0;
    std::memcpy(page.end() - 4, &first, 4);
    for (std::uint64_t offsets :
         { std::uint64_t{ 0 }, address(page.end()), address(page.end() - 4) }) {
        td.offsets = offsets;
        callFails(device, td, MBR_FAILED_REPLY, EFAULT);
    }
    send99(device);
}

TEST(TransactionError, AlreadyWaitingForAReply) {
    Manager service([](Device &device, Channel &channel) {
        EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 1u);
        channel.receive();
        reply(device, transaction({}, 11));
        expectNothing(device);
    });
    Device device;
    call(device, transaction(handle(0), 1));
    callFails(device, transaction(handle(0), 2), MBR_FAILED_REPLY, EPROTO);
    // The first one isn't affected.
    service.send();
    EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 11u);
}

TEST(TransactionError, OtherThreadsCanCallWhileOneWaits) {
    Manager service([](Device &device, Channel &) {
        EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 1u);
        // Answers the second while the first still waits.
        Thread looper([&] {
            write(device, MBC_ENTER_LOOPER);
            EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 2u);
            reply(device);
        });
        looper.join();
        reply(device);
    });
    Device device;
    call(device, transaction(handle(0), 1));
    Thread other([&] { callAndWait(device, transaction(handle(0), 2)); });
    other.join();
    expectNext(device, MBR_REPLY);
}

// Two processes call each other back and forth, on one thread each.
TEST(TransactionError, SixtyFourUnfinishedTransactions) {
    Manager service([](Device &device, Channel &) {
        minib_object_ref client = {};
        for (std::uint32_t depth = 1; depth < 64; depth += 2) {
            Event event = expectNext(device, MBR_TRANSACTION);
            EXPECT_EQ(event.transaction.code, depth);
            if (depth == 1)
                client = objectAt(device, event);
            call(device, transaction(client, depth + 1));
        }
        for (std::uint32_t depth = 64; depth > 0; depth -= 2) {
            EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, depth);
            reply(device, transaction({}, depth - 1));
        }
    });
    Device device;
    Payload payload({ ptr(OBJECT) });
    write(device, Commands().add(MBC_TRANSACTION, carrying(handle(0), 1, payload)));
    expectNext(device, MBR_ACQUIRE, OBJECT);
    expectNext(device, MBR_TRANSACTION_COMPLETE);
    write(device, MBC_ACQUIRE_DONE, ptr(OBJECT));
    for (std::uint32_t depth = 2; depth < 64; depth += 2) {
        EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, depth);
        call(device, transaction(handle(0), depth + 1));
    }
    EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 64u);
    callFails(device, transaction(handle(0), 65), MBR_FAILED_REPLY, ENOSPC);
    for (std::uint32_t depth = 64; depth > 0; depth -= 2) {
        reply(device, transaction({}, depth));
        EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, depth - 1);
    }
}

TEST(TransactionError, CallsToTheOwnProcessCountTwice) {
    Device device(0);
    becomeManager(device);
    for (std::uint32_t depth = 1; depth <= 32; depth++)
        EXPECT_EQ(
            callSelf(device, transaction(ptr(MANAGER), depth)).transaction.code,
            depth);
    callFails(device, transaction(ptr(MANAGER), 33), MBR_FAILED_REPLY, ENOSPC);
    for (std::uint32_t depth = 32; depth > 0; depth--)
        EXPECT_EQ(replySelf(device, transaction({}, depth)).transaction.code,
                  depth);
}

TEST(TransactionError, FinishedTransactionsDoNotCount) {
    Manager service([](Device &device, Channel &) {
        for (int i = 0; i < 100; i++) {
            expectNext(device, MBR_TRANSACTION);
            reply(device);
        }
    });
    Device device;
    for (int i = 0; i < 100; i++)
        callAndWait(device, transaction(handle(0), 0));
}
