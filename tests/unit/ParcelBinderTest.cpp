#include "ParcelHelpers.h"

using namespace minibinder;

namespace {

class ParcelBinder : public testing::Test {
  protected:
    void SetUp() override {
        FakeDriver::installOnce();
    }

    // Writes a new binder that only the parcel keeps alive.
    static std::weak_ptr<Binder> writeNew(Parcel &parcel) {
        auto binder = newBinder();
        parcel.writeBinder(binder);
        return binder;
    }
};

} // namespace

TEST_F(ParcelBinder, LocalRoundTrips) {
    auto binder = newBinder();
    Parcel parcel;
    parcel.writeBinder(binder);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readBinder(), binder);
    EXPECT_EQ(parcel.dataAvailable(), 0u);
}

TEST_F(ParcelBinder, ProxyRoundTrips) {
    auto proxy = Binder::at({ 7, MINIB_HANDLE });
    auto other = Binder::at({ 8, MINIB_HANDLE });
    Parcel parcel;
    parcel.writeBinder(proxy);
    parcel.writeBinder(other);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readBinder(), proxy);
    EXPECT_EQ(parcel.readBinder(), other);
}

TEST_F(ParcelBinder, IsWrittenAsTheDriverExpects) {
    auto binder = newBinder();
    auto proxy = Binder::at({ 7, MINIB_HANDLE });
    Parcel parcel;
    parcel.writeBinder(binder);
    parcel.writeBinder(proxy);
    ASSERT_EQ(parcel.offsetsSize(), 2u);
    expectValidOffsets(parcel);
    minib_object_ref refs[2];
    for (int i = 0; i < 2; i++)
        std::memcpy(&refs[i], parcel.data() + parcel.offsets()[i], sizeof(refs[i]));
    EXPECT_EQ(refs[0].ref, binder->ref().ref);
    EXPECT_EQ(refs[0].type, static_cast<__u32>(MINIB_PTR));
    EXPECT_EQ(refs[1].ref, 7u);
    EXPECT_EQ(refs[1].type, static_cast<__u32>(MINIB_HANDLE));
}

TEST_F(ParcelBinder, NullThrowsAndWritesNothing) {
    Parcel parcel;
    parcel.writeInt32(1);
    EXPECT_THROW(parcel.writeBinder(nullptr), std::invalid_argument);
    EXPECT_EQ(parcel.size(), 4u);
    EXPECT_EQ(parcel.dataPosition(), 4u);
    EXPECT_EQ(parcel.offsetsSize(), 0u);
}

TEST_F(ParcelBinder, IsAlignedAfterAnyPosition) {
    auto binder = newBinder();
    Parcel parcel;
    for (int i = 0; i < 4; i++) {
        parcel.writeInt32(i);
        parcel.writeBinder(binder);
        parcel.writeInt8(i);
    }
    EXPECT_EQ(parcel.offsetsSize(), 4u);
    EXPECT_EQ(parcel.size() % 4, 0u);
    expectValidOffsets(parcel);
    parcel.setDataPosition(0);
    for (int i = 0; i < 4; i++) {
        EXPECT_EQ(parcel.readInt32(), i);
        EXPECT_EQ(parcel.readBinder(), binder);
        EXPECT_EQ(parcel.readInt8(), i);
    }
}

TEST_F(ParcelBinder, IsKeptAliveByTheParcel) {
    std::weak_ptr<Binder> weak;
    {
        Parcel parcel;
        weak = writeNew(parcel);
        EXPECT_FALSE(weak.expired());
        parcel.setDataPosition(0);
        EXPECT_EQ(parcel.readBinder(), weak.lock());
    }
    EXPECT_TRUE(weak.expired());
}

TEST_F(ParcelBinder, OffsetsStayInOrder) {
    std::vector<std::shared_ptr<Binder>> binders;
    Parcel parcel;
    ASSERT_NE(parcel.writeInplace(5 * 16), nullptr);
    for (int i = 0; i < 5; i++)
        binders.push_back(newBinder());
    for (int i : { 3, 0, 4, 1, 2 }) {
        parcel.setDataPosition(i * 16);
        parcel.writeBinder(binders[i]);
        expectValidOffsets(parcel);
    }
    EXPECT_EQ(offsetsOf(parcel), (std::vector<std::uint32_t>{ 0, 16, 32, 48, 64 }));
    for (int i : { 4, 2, 0, 3, 1 }) {
        parcel.setDataPosition(i * 16);
        EXPECT_EQ(parcel.readBinder(), binders[i]);
    }
}

TEST_F(ParcelBinder, IsDroppedWhenAnyPartIsOverwritten) {
    for (std::uint32_t position : { 0u, 4u, 8u, 12u }) {
        Parcel parcel;
        auto weak = writeNew(parcel);
        parcel.setDataPosition(position);
        parcel.writeInt32(1);
        EXPECT_TRUE(weak.expired()) << position;
        EXPECT_EQ(parcel.offsetsSize(), 0u) << position;
        parcel.setDataPosition(0);
        EXPECT_FALSE(parcel.readBinder()) << position;
    }
}

TEST_F(ParcelBinder, IsReplacedByAnotherBinder) {
    Parcel parcel;
    auto first = writeNew(parcel);
    parcel.setDataPosition(0);
    auto second = writeNew(parcel);
    EXPECT_TRUE(first.expired());
    EXPECT_EQ(parcel.offsetsSize(), 1u);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readBinder(), second.lock());
}

TEST_F(ParcelBinder, OverwritingDropsOnlyWhatItTouches) {
    Parcel parcel;
    auto first = writeNew(parcel);
    auto second = writeNew(parcel);
    auto third = writeNew(parcel);
    auto fourth = writeNew(parcel);
    // The second and the third.
    parcel.setDataPosition(16);
    ASSERT_NE(parcel.writeInplace(32), nullptr);
    EXPECT_FALSE(first.expired());
    EXPECT_TRUE(second.expired());
    EXPECT_TRUE(third.expired());
    EXPECT_FALSE(fourth.expired());
    EXPECT_EQ(offsetsOf(parcel), (std::vector<std::uint32_t>{ 0, 48 }));
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readBinder(), first.lock());
    parcel.setDataPosition(48);
    EXPECT_EQ(parcel.readBinder(), fourth.lock());
}

TEST_F(ParcelBinder, OverwritingBetweenTwoDropsBoth) {
    Parcel parcel;
    auto first = writeNew(parcel);
    auto second = writeNew(parcel);
    parcel.setDataPosition(8);
    ASSERT_NE(parcel.writeInplace(16), nullptr);
    EXPECT_TRUE(first.expired());
    EXPECT_TRUE(second.expired());
    EXPECT_EQ(parcel.offsetsSize(), 0u);
}

TEST_F(ParcelBinder, OverwritingWithARangeOrStringDropsIt) {
    Parcel parcel;
    auto weak = writeNew(parcel);
    parcel.setDataPosition(0);
    parcel.writeRange(std::vector<int>{ 1, 2 });
    EXPECT_TRUE(weak.expired());

    parcel.setDataPosition(0);
    weak = writeNew(parcel);
    parcel.setDataPosition(0);
    parcel.writeString("hello");
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(parcel.offsetsSize(), 0u);
}

TEST_F(ParcelBinder, SetSizeDropsWhatIsPastIt) {
    Parcel parcel;
    auto first = writeNew(parcel);
    auto second = writeNew(parcel);
    parcel.setDataPosition(0);
    parcel.setSize(16);
    EXPECT_FALSE(first.expired());
    EXPECT_TRUE(second.expired());
    EXPECT_EQ(parcel.offsetsSize(), 1u);
    EXPECT_EQ(parcel.readBinder(), first.lock());
}

TEST_F(ParcelBinder, SetSizeDropsABinderThatItCuts) {
    Parcel parcel;
    auto weak = writeNew(parcel);
    parcel.setDataPosition(0);
    parcel.setSize(12);
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(parcel.offsetsSize(), 0u);
    EXPECT_FALSE(parcel.readBinder());
}

TEST_F(ParcelBinder, SetSizeToTheSameSizeDropsNothing) {
    Parcel parcel;
    auto weak = writeNew(parcel);
    parcel.setSize(parcel.size());
    EXPECT_FALSE(weak.expired());
    EXPECT_EQ(parcel.offsetsSize(), 1u);
}

// Bytes that look like a binder, but that the driver didn't translate.
TEST_F(ParcelBinder, BytesWithoutAnOffsetAreNotABinder) {
    auto binder = newBinder();
    Parcel source;
    source.writeBinder(binder);
    Parcel parcel = borrow(source.data(), source.size());
    EXPECT_FALSE(parcel.readBinder());
}

TEST_F(ParcelBinder, RangesRoundTrip) {
    std::vector<std::shared_ptr<Binder>> binders = {
        newBinder(), Binder::at({ 7, MINIB_HANDLE }), newBinder()
    };
    Parcel parcel;
    parcel.writeRange(binders);
    EXPECT_EQ(parcel.offsetsSize(), 3u);
    expectValidOffsets(parcel);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readRange<std::vector<std::shared_ptr<Binder>>>(), binders);

    std::vector<std::vector<std::shared_ptr<Binder>>> nested = { binders,
                                                                 {},
                                                                 binders };
    Parcel other;
    other.writeRange(nested);
    other.setDataPosition(0);
    EXPECT_EQ(other.readRange<decltype(nested)>(), nested);
}

TEST_F(ParcelBinder, RangeOfASubclassCanBeWritten) {
    std::vector<std::shared_ptr<LocalBinder>> binders = {
        Binder::create<LocalBinder>(), Binder::create<LocalBinder>()
    };
    Parcel parcel;
    parcel.writeRange(binders);
    parcel.setDataPosition(0);
    auto result = parcel.readRange<std::vector<std::shared_ptr<Binder>>>();
    ASSERT_TRUE(result);
    ASSERT_EQ(result->size(), 2u);
    EXPECT_EQ((*result)[0], binders[0]);
    EXPECT_EQ((*result)[1], binders[1]);
}

TEST_F(ParcelBinder, RangeWithSomethingElseCannotBeRead) {
    Parcel parcel;
    parcel.writeUint32(2);
    parcel.writeBinder(newBinder());
    parcel.writeRange(std::vector<int>(8));
    parcel.setDataPosition(0);
    EXPECT_FALSE(parcel.readRange<std::vector<std::shared_ptr<Binder>>>());
    EXPECT_EQ(parcel.dataPosition(), 0u);
}

TEST_F(ParcelBinder, NestedParcelRoundTrips) {
    auto binder = newBinder();
    auto proxy = Binder::at({ 7, MINIB_HANDLE });
    Parcel inner;
    inner.writeInt32(1);
    inner.writeBinder(binder);
    inner.writeString("inner");
    inner.writeBinder(proxy);
    inner.setError(-EPERM);

    // The binders of the inner one must stay aligned at each position of the outer.
    for (int words = 0; words < 4; words++) {
        Parcel outer;
        for (int i = 0; i < words; i++)
            outer.writeInt32(i);
        outer.writeParcelable(inner);
        outer.writeInt32(99);
        EXPECT_EQ(outer.offsetsSize(), 2u);
        EXPECT_EQ(outer.error(), 0);
        expectValidOffsets(outer);

        outer.setDataPosition(words * 4);
        auto result = outer.readParcelable<Parcel>();
        ASSERT_TRUE(result);
        EXPECT_EQ(outer.readInt32(), 99);
        EXPECT_EQ(result->error(), -EPERM);
        EXPECT_EQ(result->dataPosition(), 0u);
        EXPECT_EQ(result->size(), inner.size());
        EXPECT_EQ(result->readInt32(), 1);
        EXPECT_EQ(result->readBinder(), binder);
        EXPECT_EQ(result->readString(), "inner");
        EXPECT_EQ(result->readBinder(), proxy);
    }
}

TEST_F(ParcelBinder, NestedParcelBetweenBindersStaysInOrder) {
    std::vector<std::shared_ptr<Binder>> binders;
    for (int i = 0; i < 4; i++)
        binders.push_back(newBinder());
    Parcel inner;
    inner.writeBinder(binders[1]);
    inner.writeBinder(binders[2]);

    for (bool borrowed : { false, true }) {
        Parcel outer;
        outer.writeBinder(binders[0]);
        // The size and the error, and then the two binders.
        ASSERT_NE(outer.writeInplace(8 + 32), nullptr);
        outer.writeBinder(binders[3]);
        outer.setDataPosition(16);
        outer.writeParcelable(borrowed ? borrow(inner) : inner);
        EXPECT_EQ(offsetsOf(outer), (std::vector<std::uint32_t>{ 0, 24, 40, 56 }));

        // The binders that it holds must be in the same order.
        auto uses = binders[1].use_count();
        outer.setDataPosition(24);
        outer.writeInt32(1);
        EXPECT_EQ(binders[1].use_count(), uses - 1);
        EXPECT_EQ(offsetsOf(outer), (std::vector<std::uint32_t>{ 0, 40, 56 }));
        for (int i : { 0, 2, 3 }) {
            outer.setDataPosition(i == 0 ? 0 : 8 + i * 16);
            EXPECT_EQ(outer.readBinder(), binders[i]);
        }
    }
}

TEST_F(ParcelBinder, EmptyNestedParcelRoundTrips) {
    Parcel empty;
    empty.setError(-EPERM);

    // As the last thing in the outer one, aligned and not.
    for (int words = 0; words < 4; words++) {
        Parcel outer;
        for (int i = 0; i < words; i++)
            outer.writeInt32(i);
        outer.writeParcelable(empty);
        EXPECT_EQ(outer.offsetsSize(), 0u);
        EXPECT_EQ(outer.error(), 0);

        outer.setDataPosition(words * 4);
        auto result = outer.readParcelable<Parcel>();
        ASSERT_TRUE(result);
        EXPECT_EQ(result->size(), 0u);
        EXPECT_EQ(result->offsetsSize(), 0u);
        EXPECT_EQ(result->error(), -EPERM);
        EXPECT_EQ(outer.dataAvailable(), 0u);
    }
}

TEST_F(ParcelBinder, EmptyNestedParcelDropsOnlyWhatItTouches) {
    Parcel outer;
    auto first = writeNew(outer);
    auto second = writeNew(outer);
    auto third = writeNew(outer);
    outer.setDataPosition(16);
    outer.writeParcelable(Parcel());
    EXPECT_EQ(outer.dataPosition(), 24u);
    EXPECT_EQ(outer.size(), 48u);
    EXPECT_FALSE(first.expired());
    EXPECT_TRUE(second.expired());
    EXPECT_FALSE(third.expired());
    EXPECT_EQ(offsetsOf(outer), (std::vector<std::uint32_t>{ 0, 32 }));

    outer.setDataPosition(16);
    auto result = outer.readParcelable<Parcel>();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->size(), 0u);
    outer.setDataPosition(32);
    EXPECT_EQ(outer.readBinder(), third.lock());
}

TEST_F(ParcelBinder, NestedParcelKeepsTheBinderAlive) {
    std::optional<Parcel> result;
    std::weak_ptr<Binder> weak;
    {
        Parcel outer;
        {
            Parcel inner;
            weak = writeNew(inner);
            outer.writeParcelable(inner);
        }
        EXPECT_FALSE(weak.expired());
        outer.setDataPosition(0);
        result = outer.readParcelable<Parcel>();
    }
    ASSERT_TRUE(result);
    ASSERT_FALSE(weak.expired());
    EXPECT_EQ(result->readBinder(), weak.lock());
    result.reset();
    EXPECT_TRUE(weak.expired());
}

TEST_F(ParcelBinder, RangeOfParcelsRoundTrips) {
    auto binder = newBinder();
    std::vector<Parcel> parcels(3);
    parcels[0].writeInt32(5);
    parcels[2].writeBinder(binder);
    Parcel outer;
    outer.writeRange(parcels);
    outer.writeInt32(99);
    outer.setDataPosition(0);
    auto result = outer.readRange<std::vector<Parcel>>();
    ASSERT_TRUE(result);
    ASSERT_EQ(result->size(), 3u);
    EXPECT_EQ((*result)[0].readInt32(), 5);
    EXPECT_EQ((*result)[1].size(), 0u);
    EXPECT_EQ((*result)[2].readBinder(), binder);
    EXPECT_EQ(outer.readInt32(), 99);
}

// Whatever a truncated parcel reads as, it must not read outside its buffer.
TEST_F(ParcelBinder, TruncatedNestedParcelIsHarmless) {
    Parcel inner;
    inner.writeString("inner");
    inner.writeBinder(newBinder());
    Parcel outer;
    outer.writeParcelable(inner);
    outer.writeRange(std::vector<std::string>{ "a", "b" });
    for (std::uint32_t size = 0; size < outer.size(); size += 4) {
        Parcel parcel = borrow(outer.data(), size);
        if (auto result = parcel.readParcelable<Parcel>()) {
            result->readString();
            result->readBinder();
        }
        parcel.readRange<std::vector<std::string>>();
    }
}

// Every word of a nested parcel, including its sizes, replaced by a bad value.
TEST_F(ParcelBinder, CorruptNestedParcelIsHarmless) {
    Parcel inner;
    inner.writeString("inner");
    inner.writeBinder(Binder::at({ 7, MINIB_HANDLE }));
    Parcel outer;
    outer.writeParcelable(inner);
    auto offsets = offsetsOf(outer);
    for (std::uint32_t position = 0; position < outer.size(); position += 4) {
        // The driver writes the binders, so those can't be corrupt.
        if (position >= offsets[0] && position < offsets[0] + 16)
            continue;
        for (std::uint32_t value :
             { 0xffffffffu, 0xfffffffcu, 0x80000000u, 0x40000001u, 1000u, 3u }) {
            auto bytes = bytesOf(outer);
            std::memcpy(&bytes[position], &value, sizeof(value));
            Parcel parcel =
                borrow(bytes.data(), bytes.size(), offsets.data(), offsets.size());
            if (auto result = parcel.readParcelable<Parcel>()) {
                result->readString();
                result->readBinder();
            }
        }
    }
}
