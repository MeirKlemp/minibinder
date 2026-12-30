// Bad objects in a payload. After each of them, the context manager must see only
// the transaction with code 99.
#include "Fixtures.h"

namespace {

void expectOnly99(Device &device, Channel &) {
    Event event = expectNext(device, MBR_TRANSACTION);
    EXPECT_EQ(event.transaction.code, 99u);
    reply(device);
}

class Offsets : public testing::Test {
  protected:
    void expectRejected(const minib_transaction_data &td, int error,
                        Location where = Location::current()) {
        callFails(device, td, MBR_FAILED_REPLY, error, where);
    }
    // Writes handle 0, which is always valid here, at each offset that it fits.
    static std::vector<std::uint8_t>
    data(std::size_t size, const std::vector<std::uint32_t> &offsets) {
        std::vector<std::uint8_t> bytes(size);
        minib_object_ref object = handle(0);
        for (std::size_t offset : offsets) {
            if (offset + sizeof(object) <= size)
                std::memcpy(&bytes[offset], &object, sizeof(object));
        }
        return bytes;
    }
    void expectRejected(std::size_t size, const std::vector<std::uint32_t> &offsets,
                        int error, Location where = Location::current()) {
        auto bytes = data(size, offsets);
        expectRejected(transaction(handle(0), 0, bytes, offsets), error, where);
    }
    void TearDown() override {
        callAndWait(device, transaction(handle(0), 99));
    }

    Manager service{ expectOnly99 };
    Device device;
};

} // namespace

TEST_F(Offsets, WithoutAPayload) {
    std::vector<std::uint32_t> offsets = { 0 };
    minib_transaction_data td = transaction(handle(0), 0, {}, offsets);
    expectRejected(td, EINVAL);
}

TEST_F(Offsets, NotFullyInside) {
    expectRejected(16, { 8 }, EFAULT);
    expectRejected(16, { 16 }, EFAULT);
    expectRejected(15, { 0 }, EFAULT);
    expectRejected(8, { 0 }, EFAULT);
    expectRejected(31, { 0, 16 }, EFAULT);
    expectRejected(16, { 1 << 20 }, EFAULT);
}

TEST_F(Offsets, NotInsideBecauseOfAnOverflow) {
    expectRejected(16, { 0xfffffff8 }, EFAULT);
    expectRejected(16, { 0xfffffff0 }, EFAULT);
    expectRejected(16, { 0x80000000 }, EFAULT);
}

TEST_F(Offsets, NotAMultipleOfEight) {
    expectRejected(64, { 4 }, EINVAL);
    expectRejected(64, { 1 }, EINVAL);
    expectRejected(64, { 0, 20 }, EINVAL);
}

TEST_F(Offsets, NotIncreasing) {
    expectRejected(64, { 16, 0 }, EINVAL);
    expectRejected(64, { 0, 32, 16 }, EINVAL);
}

TEST_F(Offsets, Repeated) {
    expectRejected(64, { 0, 0 }, EINVAL);
    expectRejected(64, { 0, 16, 16 }, EINVAL);
}

TEST_F(Offsets, Overlapping) {
    // Not data(), which would write one over the other.
    std::vector<std::uint8_t> bytes(64);
    std::vector<std::uint32_t> offsets = { 0, 8 };
    minib_object_ref object = handle(0);
    std::memcpy(&bytes[0], &object, sizeof(object));
    expectRejected(transaction(handle(0), 0, bytes, offsets), EINVAL);
}

TEST_F(Offsets, UnknownType) {
    for (std::uint32_t type : { 2u, 0xffffffffu }) {
        Payload payload({ { .ref = 0, .type = type, .__pad = 0 } });
        expectRejected(carrying(handle(0), 0, payload), EINVAL);
    }
}

TEST_F(Offsets, PointerZero) {
    Payload payload({ ptr(0) });
    expectRejected(carrying(handle(0), 0, payload), EINVAL);
}

TEST_F(Offsets, UnknownHandle) {
    for (std::uint64_t number :
         { std::uint64_t{ 1234 }, ~std::uint64_t{ 0 }, std::uint64_t{ 1 } << 32 }) {
        Payload payload({ handle(number) });
        expectRejected(carrying(handle(0), 0, payload), EINVAL);
    }
}

TEST_F(Offsets, BadOneAfterGoodOnes) {
    Payload payload({ handle(0), handle(0), handle(1234) });
    expectRejected(carrying(handle(0), 0, payload), EINVAL);
}

// More offsets than the array or the payload can have. The errno isn't specified.
TEST_F(Offsets, HugeCount) {
    Payload payload({ handle(0) });
    minib_transaction_data td = carrying(handle(0), 0, payload);
    for (std::uint32_t count :
         { 0x20000000u, 0x40000000u, 0x40000001u, 0xffffffffu }) {
        td.nr_offsets = count;
        write(device, Commands().add(MBC_TRANSACTION, td));
        expectNext(device, MBR_FAILED_REPLY);
        EXPECT_LT(device.extendedError(), 0);
    }
}

TEST_F(Offsets, HugeSize) {
    Payload payload({ handle(0) });
    minib_transaction_data td = carrying(handle(0), 0, payload);
    for (std::uint32_t size : { 0x80000000u, 0xfffffff9u, 0xffffffffu }) {
        td.size = size;
        write(device, Commands().add(MBC_TRANSACTION, td));
        expectNext(device, MBR_FAILED_REPLY);
        EXPECT_LT(device.extendedError(), 0);
    }
}

TEST(OffsetsOk, AdjacentAndUpToTheEnd) {
    Manager service([](Device &device, Channel &) {
        Event event = expectNext(device, MBR_TRANSACTION);
        ASSERT_EQ(event.transaction.nr_offsets, 3u);
        std::uint32_t offsets[3];
        std::memcpy(offsets, device.at(event.transaction.offsets), sizeof(offsets));
        EXPECT_EQ(offsets[0], 0u);
        EXPECT_EQ(offsets[1], 16u);
        EXPECT_EQ(offsets[2], 40u);
        for (std::size_t i = 0; i < 3; i++)
            expectObject(objectAt(device, event, i), ptr(MANAGER));
        reply(device);
    });
    Device device;
    std::vector<std::uint8_t> data(56);
    std::vector<std::uint32_t> offsets = { 0, 16, 40 };
    minib_object_ref object = handle(0);
    for (std::uint32_t offset : offsets)
        std::memcpy(&data[offset], &object, sizeof(object));
    callAndWait(device, transaction(handle(0), 0, data, offsets));
}

TEST(OffsetsDead, HandleOfADeadProcess) {
    Manager service([](Device &device, Channel &) {
        minib_object_ref object = takeObject(device);
        Payload payload({ object });
        expectNext(device, MBR_TRANSACTION);
        reply(device, carrying({}, 0, payload));
        EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 99u);
        reply(device);
    });
    Peer owner([](Device &device, Channel &channel) {
        giveObject(device);
        channel.send();
    });
    owner.receive();
    Device device;
    Payload payload({ lookUp(device) });
    owner.stop();
    callFails(device, carrying(handle(0), 0, payload), MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(handle(0), 99));
}

TEST(OffsetsDead, HandleZeroWithoutAContextManager) {
    Manager service(registry);
    Peer owner([](Device &device, Channel &channel) {
        giveObject(device);
        write(device, MBC_ENTER_LOOPER);
        channel.send();
        EXPECT_EQ(expectNext(device, MBR_TRANSACTION).transaction.code, 99u);
        reply(device);
    });
    owner.receive();
    Device device;
    minib_object_ref object = lookUp(device);
    service.stop();
    Payload payload({ handle(0) });
    callFails(device, carrying(object, 0, payload), MBR_FAILED_REPLY, EINVAL);
    callAndWait(device, transaction(object, 99));
}
