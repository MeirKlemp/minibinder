#include "Fixtures.h"

namespace {

void replyFails(const Device &device, const minib_transaction_data &td = {}) {
    write(device, Commands().add(MBC_REPLY, td));
    expectError(device, MBR_FAILED_REPLY, EINVAL);
}

} // namespace

TEST(Reply, CallerGetsWhatWasSent) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        auto data = pattern(33);
        // The target is ignored.
        minib_transaction_data td = transaction(handle(1234), 0xfffffffe, data);
        td.flags = 0xdeadbeef;
        td.sender_pid = 1;
        td.sender_euid = 77;
        reply(device, td);
        // Only the caller reads more.
        expectNothing(device);
    });
    Device device;
    minib_transaction_data td =
        callAndWait(device, transaction(handle(0), 0)).transaction;
    expectObject(td.target, {});
    EXPECT_EQ(td.code, 0xfffffffeu);
    EXPECT_EQ(td.flags, 0xdeadbeefu);
    EXPECT_EQ(td.size, 33u);
    EXPECT_EQ(td.nr_offsets, 0u);
    EXPECT_EQ(td.buffer % 8, 0u);
    EXPECT_EQ(td.sender_euid, geteuid());
    EXPECT_NE(td.sender_pid, 1u);
    EXPECT_EQ(device.payload(td), pattern(33));
}

TEST(Reply, SenderIsTheReplier) {
    Manager service([](Device &device, Channel &channel) {
        channel.send(getpid());
        expectNext(device, MBR_TRANSACTION);
        reply(device);
    });
    Device device;
    EXPECT_EQ(callAndWait(device, transaction(handle(0), 0)).transaction.sender_pid,
              service.receive());
}

TEST(Reply, BadTargetTypeIsIgnored) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        reply(device, transaction({ .ref = 5, .type = 99, .__pad = 0 }, 0));
    });
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    expectObject(event.transaction.target, {});
}

TEST(Reply, NothingToAnswerFailsWithEINVAL) {
    Device device;
    replyFails(device);
}

TEST(Reply, SecondReplyFailsWithEINVAL) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        reply(device);
        replyFails(device);
    });
    Device device;
    callAndWait(device, transaction(handle(0), 0));
    expectNothing(device);
}

TEST(Reply, FromAnotherThreadFailsWithEINVAL) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        Thread other([&] { replyFails(device); });
        other.join();
        reply(device, transaction({}, 1));
    });
    Device device;
    Event event = callAndWait(device, transaction(handle(0), 0));
    EXPECT_EQ(event.transaction.code, 1u);
}

TEST(Reply, WhileWaitingForAReplyFailsWithEINVAL) {
    Manager service([](Device &device, Channel &channel) {
        expectNext(device, MBR_TRANSACTION);
        channel.receive();
        reply(device, transaction({}, 1));
    });
    Device device;
    call(device, transaction(handle(0), 0));
    replyFails(device);
    service.send();
    EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 1u);
}

// The service received a transaction, but calls the client back before it answers.
TEST(Reply, WhileWaitingForACallbackFailsWithEINVAL) {
    Manager service([](Device &device, Channel &channel) {
        Event event = expectNext(device, MBR_TRANSACTION);
        call(device, transaction(objectAt(device, event), 0));
        replyFails(device, transaction({}, 1));
        channel.send();
        EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 2u);
        reply(device, transaction({}, 3));
    });
    Device device;
    sendObject(device, MBC_TRANSACTION, handle(0));
    expectNext(device, MBR_TRANSACTION);
    service.receive();
    reply(device, transaction({}, 2));
    EXPECT_EQ(expectNext(device, MBR_REPLY).transaction.code, 3u);
}

TEST(Reply, BiggerThanTheCallersMappingFailsForTheCaller) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        auto big = pattern(4097);
        reply(device, transaction({}, 0, big));
        // It was answered.
        replyFails(device);
        expectNext(device, MBR_TRANSACTION);
        auto fits = pattern(4096);
        reply(device, transaction({}, 0, fits));
    });
    Device device(4096);
    call(device, transaction(handle(0), 0));
    expectError(device, MBR_FAILED_REPLY, EINVAL);
    Event event = callAndWait(device, transaction(handle(0), 0));
    EXPECT_EQ(device.payload(event.transaction), pattern(4096));
}

TEST(Reply, NoRoomInTheCallersBufferFailsForTheCaller) {
    Manager service([](Device &device, Channel &) {
        auto data = pattern(3000);
        for (int i = 0; i < 3; i++) {
            expectNext(device, MBR_TRANSACTION);
            reply(device, transaction({}, 0, data));
        }
    });
    Device device(4096);
    Event event = callAndWait(device, transaction(handle(0), 0));
    call(device, transaction(handle(0), 0));
    expectError(device, MBR_FAILED_REPLY, ENOSPC);
    freeBuffer(device, event);
    event = callAndWait(device, transaction(handle(0), 0));
    EXPECT_EQ(device.payload(event.transaction), pattern(3000));
}

TEST(Reply, UnreadablePayloadFailsForTheCaller) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        GuardedPage page;
        minib_transaction_data td = transaction({}, 0);
        td.size = 16;
        td.buffer = address(page.end() - 8);
        reply(device, td);
    });
    Device device;
    call(device, transaction(handle(0), 0));
    expectError(device, MBR_FAILED_REPLY, EFAULT);
}

TEST(Reply, BadObjectFailsForTheCaller) {
    Manager service([](Device &device, Channel &) {
        expectNext(device, MBR_TRANSACTION);
        Payload payload({ handle(1234) });
        reply(device, carrying({}, 0, payload));
    });
    Device device;
    call(device, transaction(handle(0), 0));
    expectError(device, MBR_FAILED_REPLY, EINVAL);
}

TEST(Reply, ToADeadCallerStillCompletes) {
    Peer client([](Device &device, Channel &channel) {
        channel.receive();
        call(device, transaction(handle(0), 0));
    });
    Device device;
    becomeManager(device);
    client.send();
    expectNext(device, MBR_TRANSACTION);
    client.kill();
    auto data = pattern(100);
    reply(device, transaction({}, 0, data));
    replyFails(device);
}
