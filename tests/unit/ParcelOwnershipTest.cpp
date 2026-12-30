// Copying, moving, and borrowed buffers, whose callback must run exactly once.
#include "ParcelHelpers.h"

using namespace minibinder;

namespace {

class ParcelOwnership : public testing::Test {
  protected:
    void SetUp() override {
        FakeDriver::installOnce();
        gFrees = 0;
        gFreed = nullptr;
    }

    // An int32, a binder and a string.
    Parcel sample() {
        Parcel parcel;
        parcel.writeInt32(5);
        parcel.writeBinder(binder);
        parcel.writeString("hello");
        parcel.setDataPosition(0);
        return parcel;
    }
    void expectSample(Parcel &parcel) {
        parcel.setDataPosition(0);
        EXPECT_EQ(parcel.readInt32(), 5);
        EXPECT_EQ(parcel.readBinder(), binder);
        EXPECT_EQ(parcel.readString(), "hello");
        EXPECT_EQ(parcel.offsetsSize(), 1u);
    }

    std::shared_ptr<Binder> binder = newBinder();
};

} // namespace

TEST_F(ParcelOwnership, CopyIsEqualAndIndependent) {
    Parcel parcel = sample();
    parcel.setError(-EPERM);
    parcel.setDataPosition(4);
    Parcel copy(parcel);
    EXPECT_EQ(copy.dataPosition(), 4u);
    EXPECT_EQ(copy.error(), -EPERM);
    EXPECT_EQ(bytesOf(copy), bytesOf(parcel));
    EXPECT_EQ(offsetsOf(copy), offsetsOf(parcel));

    parcel.setDataPosition(0);
    parcel.writeInt32(6);
    parcel.clearError();
    EXPECT_EQ(copy.error(), -EPERM);
    expectSample(copy);
    copy.setDataPosition(0);
    copy.writeInt32(7);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readInt32(), 6);
}

TEST_F(ParcelOwnership, CopyKeepsTheBinderAlive) {
    std::weak_ptr<Binder> weak = binder;
    std::optional<Parcel> parcel = sample();
    Parcel copy(*parcel);
    binder.reset();
    parcel.reset();
    EXPECT_FALSE(weak.expired());
    copy.setDataPosition(4);
    EXPECT_EQ(copy.readBinder(), weak.lock());
}

TEST_F(ParcelOwnership, MoveTakesEverything) {
    Parcel parcel = sample();
    parcel.setError(-EPERM);
    parcel.setDataPosition(4);
    Parcel moved(std::move(parcel));
    EXPECT_EQ(moved.dataPosition(), 4u);
    EXPECT_EQ(moved.error(), -EPERM);
    expectSample(moved);
}

TEST_F(ParcelOwnership, MovedFromIsEmptyAndUsable) {
    for (bool borrowed : { false, true }) {
        Parcel parcel = borrowed ? borrow(sample()) : sample();
        parcel.setError(-EPERM);
        parcel.setDataPosition(4);
        Parcel moved(std::move(parcel));
        EXPECT_EQ(parcel.size(), 0u);
        EXPECT_EQ(parcel.dataPosition(), 0u);
        EXPECT_EQ(parcel.offsetsSize(), 0u);
        EXPECT_EQ(parcel.error(), 0);
        parcel.writeInt32(8);
        parcel.setDataPosition(0);
        EXPECT_EQ(parcel.readInt32(), 8);
        expectSample(moved);
    }
}

TEST_F(ParcelOwnership, AssignmentReplacesTheContent) {
    auto old = newBinder();
    std::weak_ptr<Binder> weak = old;
    Parcel target;
    target.writeBinder(std::move(old));
    target.setError(-EIO);
    Parcel source = sample();
    target = source;
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(target.error(), 0);
    expectSample(target);
    expectSample(source);

    Parcel moveTarget;
    moveTarget = std::move(source);
    expectSample(moveTarget);
}

TEST_F(ParcelOwnership, SelfAssignmentChangesNothing) {
    Parcel parcel = sample();
    Parcel &same = parcel;
    parcel = same;
    expectSample(parcel);
}

TEST_F(ParcelOwnership, BorrowedReadsTheBuffer) {
    {
        Parcel parcel = borrow(sample());
        const std::uint8_t *data = parcel.data();
        EXPECT_EQ(parcel.dataPosition(), 0u);
        EXPECT_EQ(parcel.dataAvailable(), parcel.size());
        EXPECT_EQ(parcel.error(), 0);
        expectSample(parcel);
        // Reading doesn't need a copy.
        EXPECT_EQ(parcel.data(), data);
        EXPECT_EQ(gFrees, 0);
    }
    EXPECT_EQ(gFrees, 1);
}

TEST_F(ParcelOwnership, CallbackGetsTheBuffer) {
    const std::uint8_t *data;
    {
        Parcel parcel = borrow(sample());
        data = parcel.data();
    }
    EXPECT_EQ(gFreed, data);
    EXPECT_EQ(gFrees, 1);
}

TEST_F(ParcelOwnership, BorrowedCanBeWritten) {
    {
        Parcel parcel = borrow(sample());
        parcel.setDataPosition(parcel.size());
        parcel.writeInt32(9);
        expectSample(parcel);
        EXPECT_EQ(parcel.readInt32(), 9);
        parcel.setDataPosition(0);
        parcel.writeInt32(5);
        expectSample(parcel);
    }
    EXPECT_EQ(gFrees, 1);
}

TEST_F(ParcelOwnership, BorrowedKeepsItsBindersOnceItIsWritten) {
    std::weak_ptr<Binder> weak = binder;
    Parcel parcel = borrow(sample());
    parcel.setDataPosition(parcel.size());
    parcel.writeInt32(9);
    binder.reset();
    ASSERT_FALSE(weak.expired());
    parcel.setDataPosition(4);
    EXPECT_EQ(parcel.readBinder(), weak.lock());
}

TEST_F(ParcelOwnership, OverwritingInABorrowedParcelDropsTheBinder) {
    {
        Parcel parcel = borrow(sample());
        parcel.setDataPosition(offsetsOf(parcel)[0]);
        parcel.writeInt32(9);
        EXPECT_EQ(parcel.offsetsSize(), 0u);
        parcel.setDataPosition(4);
        EXPECT_FALSE(parcel.readBinder());
    }
    EXPECT_EQ(gFrees, 1);
}

TEST_F(ParcelOwnership, BorrowedCanBeTruncated) {
    {
        Parcel parcel = borrow(sample());
        parcel.setSize(4);
        EXPECT_EQ(parcel.size(), 4u);
        EXPECT_EQ(parcel.offsetsSize(), 0u);
        parcel.setDataPosition(0);
        EXPECT_EQ(parcel.readInt32(), 5);
        EXPECT_FALSE(parcel.readInt32());
    }
    EXPECT_EQ(gFrees, 1);
}

TEST_F(ParcelOwnership, CopyOfBorrowedOutlivesIt) {
    std::optional<Parcel> parcel = borrow(sample());
    Parcel copy(*parcel);
    expectSample(*parcel);
    parcel.reset();
    EXPECT_EQ(gFrees, 1);
    expectSample(copy);
}

TEST_F(ParcelOwnership, CopyOfBorrowedKeepsTheBinderAlive) {
    std::weak_ptr<Binder> weak = binder;
    std::optional<Parcel> parcel = borrow(sample());
    Parcel copy(*parcel);
    parcel.reset();
    binder.reset();
    EXPECT_FALSE(weak.expired());
}

TEST_F(ParcelOwnership, MovingBorrowedFreesOnce) {
    {
        std::optional<Parcel> parcel = borrow(sample());
        Parcel moved(std::move(*parcel));
        parcel.reset();
        EXPECT_EQ(gFrees, 0);
        expectSample(moved);
        Parcel assigned;
        assigned = std::move(moved);
        EXPECT_EQ(gFrees, 0);
        expectSample(assigned);
    }
    EXPECT_EQ(gFrees, 1);
}

TEST_F(ParcelOwnership, AssigningOverBorrowedFreesIt) {
    Parcel parcel = borrow(sample());
    parcel = Parcel();
    EXPECT_EQ(gFrees, 1);
    EXPECT_EQ(parcel.size(), 0u);
}

TEST_F(ParcelOwnership, BorrowedCanBeNested) {
    Parcel outer;
    {
        Parcel inner = borrow(sample());
        outer.writeParcelable(inner);
    }
    EXPECT_EQ(gFrees, 1);
    outer.setDataPosition(0);
    auto result = outer.readParcelable<Parcel>();
    ASSERT_TRUE(result);
    expectSample(*result);
}

// The nested parcel is read out of a borrowed one, and used after that is freed.
TEST_F(ParcelOwnership, NestedInBorrowedOutlivesIt) {
    std::optional<Parcel> result;
    {
        Parcel outer;
        outer.writeParcelable(sample());
        Parcel received = borrow(outer);
        result = received.readParcelable<Parcel>();
    }
    EXPECT_EQ(gFrees, 1);
    ASSERT_TRUE(result);
    expectSample(*result);
}

TEST_F(ParcelOwnership, BorrowedWithoutACallback) {
    alignas(8) const std::uint8_t data[4] = { 5, 0, 0, 0 };
    {
        Parcel parcel(data, sizeof(data), nullptr, 0, nullptr);
        EXPECT_EQ(parcel.readInt32(), 5);
        // Copies the data, which gives up the buffer.
        parcel.writeInt32(6);
        parcel.setDataPosition(0);
        EXPECT_EQ(parcel.readInt32(), 5);
    }
    EXPECT_EQ(data[0], 5);
}

TEST_F(ParcelOwnership, BadBorrowedSizeThrows) {
    for (std::uint32_t size : { 1u, 5u, 7u })
        EXPECT_THROW(borrow("12345678", size), std::invalid_argument) << size;
    // The buffers were freed.
    EXPECT_EQ(gFrees, 3);
}
