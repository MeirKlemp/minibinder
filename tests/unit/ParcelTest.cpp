// Integers, positions, errors, strings and ranges. Binders are in
// ParcelBinderTest.cpp, and copies and borrowed buffers in ParcelOwnershipTest.cpp.
#include "ParcelHelpers.h"

#include <array>
#include <climits>
#include <deque>
#include <limits>
#include <list>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace minibinder;

namespace {

struct Point {
    std::int32_t x = 0;
    std::string name;

    bool operator==(const Point &) const = default;
};

} // namespace

template <> void Parcel::writeParcelable(const Point &point) {
    writeInt32(point.x);
    writeString(point.name);
}

template <> std::optional<Point> Parcel::readParcelable() {
    auto x = readInt32();
    auto name = readString();
    if (!x || !name)
        return std::nullopt;
    return Point{ *x, *name };
}

namespace {

// Writes the range, reads it back as a Result, and expects nothing left.
template <class Result, class R> Result roundTrip(const R &range) {
    Parcel parcel;
    parcel.writeRange(range);
    EXPECT_EQ(parcel.size() % 4, 0u);
    parcel.writeInt32(77);
    parcel.setDataPosition(0);
    auto result = parcel.readRange<Result>();
    EXPECT_TRUE(result);
    EXPECT_EQ(parcel.readInt32(), 77);
    return result.value_or(Result());
}

template <class R> void expectUnreadable(const std::vector<std::uint32_t> &words) {
    Parcel parcel = borrowWords(words);
    EXPECT_FALSE(parcel.readRange<R>());
    EXPECT_EQ(parcel.dataPosition(), 0u);
}

} // namespace

TEST(Parcel, IsEmptyAtFirst) {
    Parcel parcel;
    EXPECT_EQ(parcel.size(), 0u);
    EXPECT_EQ(parcel.dataPosition(), 0u);
    EXPECT_EQ(parcel.dataAvailable(), 0u);
    EXPECT_EQ(parcel.offsetsSize(), 0u);
    EXPECT_EQ(parcel.error(), 0);
}

TEST(Parcel, CapacityDoesNotChangeTheSize) {
    Parcel parcel(100);
    EXPECT_GE(parcel.capacity(), 100u);
    EXPECT_EQ(parcel.size(), 0u);
}

TEST(Parcel, IntegersRoundTrip) {
    Parcel parcel;
    auto write = [&]<class T>(void (Parcel::*method)(T)) {
        (parcel.*method)(std::numeric_limits<T>::min());
        (parcel.*method)(std::numeric_limits<T>::max());
        (parcel.*method)(T(1));
    };
    write(&Parcel::writeInt8);
    write(&Parcel::writeUint8);
    write(&Parcel::writeInt16);
    write(&Parcel::writeUint16);
    write(&Parcel::writeInt32);
    write(&Parcel::writeUint32);
    write(&Parcel::writeInt64);
    write(&Parcel::writeUint64);

    parcel.setDataPosition(0);
    auto expect = [&]<class T>(std::optional<T> (Parcel::*method)()) {
        EXPECT_EQ((parcel.*method)(), std::numeric_limits<T>::min());
        EXPECT_EQ((parcel.*method)(), std::numeric_limits<T>::max());
        EXPECT_EQ((parcel.*method)(), T(1));
    };
    expect(&Parcel::readInt8);
    expect(&Parcel::readUint8);
    expect(&Parcel::readInt16);
    expect(&Parcel::readUint16);
    expect(&Parcel::readInt32);
    expect(&Parcel::readUint32);
    expect(&Parcel::readInt64);
    expect(&Parcel::readUint64);
    EXPECT_EQ(parcel.dataAvailable(), 0u);
}

TEST(Parcel, BooleansRoundTrip) {
    Parcel parcel;
    parcel.writeBoolean(true);
    parcel.writeBoolean(false);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readBoolean(), true);
    EXPECT_EQ(parcel.readBoolean(), false);
}

TEST(Parcel, SizeStaysAMultipleOfFour) {
    Parcel parcel;
    auto check = [&] {
        EXPECT_EQ(parcel.size() % 4, 0u);
        EXPECT_EQ(parcel.dataPosition(), parcel.size());
        EXPECT_GE(parcel.capacity(), parcel.size());
    };
    parcel.writeInt8(1);
    check();
    parcel.writeBoolean(true);
    check();
    parcel.writeUint16(1);
    check();
    parcel.writeInt64(1);
    check();
    parcel.writeString("abcde");
    check();
    parcel.writeRange(std::vector<std::uint8_t>{ 1, 2, 3 });
    check();
    ASSERT_NE(parcel.writeInplace(5), nullptr);
    check();
}

TEST(Parcel, EmptyParcelHasNothingToRead) {
    Parcel parcel;
    EXPECT_FALSE(parcel.readBoolean());
    EXPECT_FALSE(parcel.readInt8());
    EXPECT_FALSE(parcel.readUint8());
    EXPECT_FALSE(parcel.readInt16());
    EXPECT_FALSE(parcel.readUint16());
    EXPECT_FALSE(parcel.readInt32());
    EXPECT_FALSE(parcel.readUint32());
    EXPECT_FALSE(parcel.readInt64());
    EXPECT_FALSE(parcel.readUint64());
    EXPECT_FALSE(parcel.readBinder());
    EXPECT_FALSE(parcel.readString());
    EXPECT_FALSE(parcel.readRange<std::vector<int>>());
    EXPECT_FALSE(parcel.readParcelable<Parcel>());
    EXPECT_EQ(parcel.readInplace(1), nullptr);
}

TEST(Parcel, HalfAnInt64CannotBeRead) {
    Parcel parcel = borrowWords({ 1 });
    EXPECT_FALSE(parcel.readInt64());
    EXPECT_FALSE(parcel.readUint64());
}

TEST(Parcel, InplaceRoundTrips) {
    Parcel parcel;
    std::uint8_t *written = parcel.writeInplace(5);
    ASSERT_NE(written, nullptr);
    std::memcpy(written, "abcde", 5);
    parcel.writeInt32(7);
    parcel.setDataPosition(0);
    const std::uint8_t *read = parcel.readInplace(5);
    ASSERT_NE(read, nullptr);
    EXPECT_EQ(std::memcmp(read, "abcde", 5), 0);
    EXPECT_EQ(parcel.readInt32(), 7);
}

TEST(Parcel, InplaceBeyondTheEndCannotBeRead) {
    Parcel parcel = borrowWords({ 1, 2 });
    EXPECT_EQ(parcel.readInplace(9), nullptr);
    EXPECT_EQ(parcel.readInplace(0x7fffffff), nullptr);
    // These overflow when they are aligned or added to the position.
    EXPECT_EQ(parcel.readInplace(UINT_MAX), nullptr);
    EXPECT_EQ(parcel.readInplace(UINT_MAX - 3), nullptr);
    ASSERT_TRUE(parcel.readInt32());
    EXPECT_EQ(parcel.readInplace(5), nullptr);
    EXPECT_EQ(parcel.readInplace(UINT_MAX), nullptr);
    EXPECT_EQ(parcel.readInplace(UINT_MAX - 3), nullptr);
}

TEST(Parcel, PositionAndAvailable) {
    Parcel parcel;
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    parcel.writeInt32(3);
    EXPECT_EQ(parcel.dataPosition(), 12u);
    EXPECT_EQ(parcel.dataAvailable(), 0u);
    parcel.setDataPosition(4);
    EXPECT_EQ(parcel.dataPosition(), 4u);
    EXPECT_EQ(parcel.dataAvailable(), 8u);
    EXPECT_EQ(parcel.readInt32(), 2);
    EXPECT_EQ(parcel.dataPosition(), 8u);
    parcel.setDataPosition(12);
    EXPECT_FALSE(parcel.readInt32());
}

TEST(Parcel, WritesOverwriteAtThePosition) {
    Parcel parcel;
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    parcel.writeInt32(3);
    parcel.setDataPosition(4);
    parcel.writeInt32(20);
    EXPECT_EQ(parcel.size(), 12u);
    EXPECT_EQ(parcel.dataPosition(), 8u);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readInt32(), 1);
    EXPECT_EQ(parcel.readInt32(), 20);
    EXPECT_EQ(parcel.readInt32(), 3);
}

TEST(Parcel, OverwritingCanGrow) {
    Parcel parcel;
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    parcel.setDataPosition(4);
    parcel.writeInt64(-1);
    EXPECT_GE(parcel.size(), 12u);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readInt32(), 1);
    EXPECT_EQ(parcel.readInt64(), -1);
}

TEST(Parcel, SetSizeShrinks) {
    Parcel parcel;
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    parcel.setDataPosition(0);
    parcel.setSize(4);
    EXPECT_EQ(parcel.size(), 4u);
    EXPECT_EQ(parcel.readInt32(), 1);
    EXPECT_FALSE(parcel.readInt32());
}

TEST(Parcel, NothingToReadWhenShrunkBelowThePosition) {
    Parcel parcel;
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    parcel.setSize(4);
    EXPECT_FALSE(parcel.readInt32());
    EXPECT_FALSE(parcel.readInt64());
    EXPECT_EQ(parcel.readInplace(4), nullptr);
}

TEST(Parcel, SetSizeGrowsUpToTheCapacity) {
    Parcel parcel(16);
    parcel.setSize(16);
    EXPECT_EQ(parcel.size(), 16u);
    EXPECT_EQ(parcel.dataAvailable(), 16u);
    EXPECT_NE(parcel.readInplace(16), nullptr);
}

TEST(Parcel, ErrorIsKeptUntilCleared) {
    Parcel parcel;
    parcel.setError(-EINVAL);
    EXPECT_EQ(parcel.error(), -EINVAL);
    parcel.clearError();
    EXPECT_EQ(parcel.error(), 0);
}

TEST(Parcel, SetSizeGrowsTheCapacity) {
    Parcel parcel;
    parcel.writeInt32(5);
    std::uint32_t size = parcel.capacity() + 100;
    parcel.setSize(size);
    EXPECT_EQ(parcel.size(), size);
    EXPECT_GE(parcel.capacity(), size);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readInt32(), 5);
    while (parcel.dataAvailable())
        ASSERT_EQ(parcel.readInt32(), 0);
}

TEST(Parcel, BadPositionThrowsAndChangesNothing) {
    Parcel parcel;
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    parcel.setDataPosition(4);
    for (std::uint32_t position : { 12u, UINT_MAX - 3, UINT_MAX, 1u, 2u, 7u })
        EXPECT_THROW(parcel.setDataPosition(position), std::invalid_argument);
    EXPECT_EQ(parcel.dataPosition(), 4u);
    EXPECT_EQ(parcel.readInt32(), 2);
}

TEST(Parcel, UnalignedSizeThrowsAndChangesNothing) {
    Parcel parcel(100);
    parcel.writeInt32(1);
    parcel.writeInt32(2);
    for (std::uint32_t size : { 1u, 6u, 7u, 9u })
        EXPECT_THROW(parcel.setSize(size), std::invalid_argument);
    EXPECT_EQ(parcel.size(), 8u);
    EXPECT_EQ(parcel.dataPosition(), 8u);
}

TEST(Parcel, ReadInplaceOfNothingFails) {
    Parcel parcel = borrowWords({ 1, 2 });
    EXPECT_EQ(parcel.readInplace(0), nullptr);
    EXPECT_EQ(parcel.dataPosition(), 0u);
}

TEST(Parcel, FailedReadKeepsThePosition) {
    // After the first word, one is left. It's a length that is too long.
    Parcel parcel = borrowWords({ 0, 100 });
    parcel.setDataPosition(4);
    EXPECT_FALSE(parcel.readInt64());
    EXPECT_FALSE(parcel.readUint64());
    EXPECT_FALSE(parcel.readIntegral<long long>());
    EXPECT_EQ(parcel.readInplace(5), nullptr);
    EXPECT_FALSE(parcel.readString());
    EXPECT_FALSE(parcel.readBinder());
    EXPECT_FALSE(parcel.readRange<std::vector<int>>());
    EXPECT_FALSE(parcel.readParcelable<Parcel>());
    EXPECT_EQ(parcel.dataPosition(), 4u);
    EXPECT_EQ(parcel.readInt32(), 100);
    EXPECT_FALSE(parcel.readInt8());
    EXPECT_FALSE(parcel.readBoolean());
    EXPECT_EQ(parcel.dataPosition(), 8u);
}

namespace {

template <class T> class ParcelIntegral : public testing::Test {};
using Integrals =
    testing::Types<bool, char, signed char, unsigned char, wchar_t, char8_t,
                   char16_t, char32_t, short, unsigned short, int, unsigned, long,
                   unsigned long, long long, unsigned long long>;

} // namespace

TYPED_TEST_SUITE(ParcelIntegral, Integrals);

TYPED_TEST(ParcelIntegral, RoundTrips) {
    using Limits = std::numeric_limits<TypeParam>;
    Parcel parcel;
    for (TypeParam value : { Limits::min(), Limits::max(), TypeParam(1) })
        parcel.template writeIntegral<TypeParam>(value);
    parcel.setDataPosition(0);
    for (TypeParam value : { Limits::min(), Limits::max(), TypeParam(1) })
        EXPECT_TRUE(parcel.template readIntegral<TypeParam>() == value);
    EXPECT_FALSE(parcel.template readIntegral<TypeParam>());
}

TEST(ParcelIntegralLayout, IsTheSameAsTheFixedSizeMethods) {
    Parcel parcel;
    parcel.writeIntegral<long long>(-5);
    parcel.writeIntegral<char16_t>(6);
    parcel.writeIntegral<signed char>(-7);
    parcel.writeIntegral(true);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readInt64(), -5);
    EXPECT_EQ(parcel.readUint16(), 6);
    EXPECT_EQ(parcel.readInt8(), -7);
    EXPECT_EQ(parcel.readBoolean(), true);
}

TEST(Parcel, CanBePrinted) {
    Parcel parcel;
    parcel.writeString("hello");
    std::ostringstream os;
    os << parcel << Parcel();
    EXPECT_TRUE(os.good());
}

TEST(ParcelString, RoundTrips) {
    using namespace std::string_literals;
    std::vector<std::string> strings = {
        "",        "a",   "abc",       "abcd",       "abcde",
        "a\0b\0"s, "\0"s, "\xff\xfe"s, "h\u00e9llo", std::string(100000, 'x')
    };
    Parcel parcel;
    for (const auto &string : strings)
        parcel.writeString(string);
    parcel.setDataPosition(0);
    for (const auto &string : strings)
        EXPECT_EQ(parcel.readString(), string);
    EXPECT_EQ(parcel.dataAvailable(), 0u);
}

TEST(ParcelString, IsARangeOfCharacters) {
    Parcel parcel;
    parcel.writeString("hello");
    parcel.writeRange(std::string("world"));
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readRange<std::vector<char>>(),
              (std::vector<char>{ 'h', 'e', 'l', 'l', 'o' }));
    EXPECT_EQ(parcel.readString(), "world");
}

TEST(ParcelString, LongerThanTheDataCannotBeRead) {
    for (std::uint32_t length : { 5u, 0x7fffffffu, UINT_MAX - 3, UINT_MAX }) {
        Parcel parcel = borrowWords({ length, 0x61616161 });
        EXPECT_FALSE(parcel.readString()) << length;
    }
}

TEST(ParcelRange, IntegersRoundTrip) {
    std::vector<std::int8_t> int8s = { -128, 0, 127 };
    EXPECT_EQ(roundTrip<std::vector<std::int8_t>>(int8s), int8s);
    std::vector<std::uint16_t> uint16s = { 0, 1, 65535 };
    EXPECT_EQ(roundTrip<std::vector<std::uint16_t>>(uint16s), uint16s);
    std::vector<std::int32_t> int32s = { INT_MIN, 0, INT_MAX };
    EXPECT_EQ(roundTrip<std::vector<std::int32_t>>(int32s), int32s);
    std::vector<std::uint64_t> uint64s = { 0, UINT64_MAX };
    EXPECT_EQ(roundTrip<std::vector<std::uint64_t>>(uint64s), uint64s);
}

TEST(ParcelRange, EmptyRoundTrips) {
    EXPECT_TRUE(roundTrip<std::vector<int>>(std::vector<int>()).empty());
    EXPECT_TRUE(roundTrip<std::vector<bool>>(std::vector<bool>()).empty());
    EXPECT_TRUE(
        roundTrip<std::vector<std::string>>(std::vector<std::string>()).empty());
}

TEST(ParcelRange, BooleansRoundTrip) {
    std::vector<bool> bools = { true, false, false, true, true };
    EXPECT_EQ(roundTrip<std::vector<bool>>(bools), bools);
    std::array<bool, 3> array = { false, true, false };
    EXPECT_EQ(roundTrip<std::list<bool>>(array),
              (std::list<bool>{ false, true, false }));
}

TEST(ParcelRange, AnyContainerCanBeWrittenAndRead) {
    std::vector<int> expected = { 1, 2, 3 };
    EXPECT_EQ(roundTrip<std::vector<int>>(std::list<int>{ 1, 2, 3 }), expected);
    EXPECT_EQ(roundTrip<std::vector<int>>(std::set<int>{ 3, 2, 1 }), expected);
    EXPECT_EQ(roundTrip<std::vector<int>>(std::array{ 1, 2, 3 }), expected);
    EXPECT_EQ(roundTrip<std::vector<int>>(std::span<const int>(expected)),
              expected);
    EXPECT_EQ(roundTrip<std::vector<int>>(std::views::iota(1, 4)), expected);
    EXPECT_EQ(roundTrip<std::list<int>>(expected), (std::list<int>{ 1, 2, 3 }));
    EXPECT_EQ(roundTrip<std::deque<int>>(expected), (std::deque<int>{ 1, 2, 3 }));
}

TEST(ParcelRange, IntegersArePacked) {
    Parcel parcel;
    parcel.writeRange(std::vector<std::uint8_t>(8, 1));
    EXPECT_EQ(parcel.size(), 12u);
}

TEST(ParcelRange, NestedRangesRoundTrip) {
    std::vector<std::vector<std::string>> nested = { {},
                                                     { "a", "" },
                                                     { "bcdef", "ghi", "jk" } };
    EXPECT_EQ(roundTrip<decltype(nested)>(nested), nested);
    std::list<std::vector<std::uint8_t>> bytes = { { 1 }, {}, { 2, 3, 4, 5, 6 } };
    EXPECT_EQ(roundTrip<decltype(bytes)>(bytes), bytes);
}

TEST(ParcelRange, StringViewsCanBeWritten) {
    std::vector<std::string_view> views = { "ab", "cde" };
    EXPECT_EQ(roundTrip<std::vector<std::string>>(views),
              (std::vector<std::string>{ "ab", "cde" }));
}

TEST(ParcelRange, ParcelablesRoundTrip) {
    std::vector<Point> points = { { 1, "one" }, { -2, "" } };
    EXPECT_EQ(roundTrip<std::vector<Point>>(points), points);
}

TEST(ParcelRange, ReadInplaceReplacesTheContent) {
    Parcel parcel;
    parcel.writeRange(std::vector<int>{ 1, 2 });
    parcel.setDataPosition(0);
    std::vector<int> result = { 7, 8, 9 };
    EXPECT_TRUE(parcel.readRangeInplace(result));
    EXPECT_EQ(result, (std::vector<int>{ 1, 2 }));
}

TEST(ParcelRange, MoreThanTheDataCannotBeRead) {
    expectUnreadable<std::vector<std::uint8_t>>({ 9, 0, 0 });
    expectUnreadable<std::vector<std::int32_t>>({ 3, 0, 0 });
    expectUnreadable<std::vector<std::int64_t>>({ 2, 0, 0 });
    expectUnreadable<std::vector<bool>>({ 9, 0, 0 });
    expectUnreadable<std::vector<std::string>>({ 3, 0, 0 });
}

TEST(ParcelRange, HugeCountCannotBeRead) {
    // The last ones overflow when they are multiplied by the size of an element.
    for (std::uint32_t count :
         { UINT_MAX, 0x7fffffffu, 0x80000000u, 0x40000001u, 0x20000001u }) {
        expectUnreadable<std::vector<std::uint8_t>>({ count, 0, 0 });
        expectUnreadable<std::vector<std::uint16_t>>({ count, 0, 0 });
        expectUnreadable<std::vector<std::int32_t>>({ count, 0, 0 });
        expectUnreadable<std::vector<std::int64_t>>({ count, 0, 0 });
        expectUnreadable<std::vector<bool>>({ count, 0, 0 });
        expectUnreadable<std::list<std::int32_t>>({ count, 0, 0 });
        expectUnreadable<std::vector<std::string>>({ count, 0, 0 });
        expectUnreadable<std::vector<std::vector<int>>>({ count, 0, 0 });
        expectUnreadable<std::vector<std::shared_ptr<Binder>>>({ count, 0, 0 });
        expectUnreadable<std::vector<Parcel>>({ count, 0, 0 });
    }
}

TEST(ParcelRange, FailureOfAnElementRestoresThePosition) {
    Parcel parcel;
    parcel.writeInt32(5);
    std::uint32_t start = parcel.dataPosition();
    parcel.writeUint32(2);
    parcel.writeString("good");
    parcel.writeUint32(100); // A string that is longer than the parcel.
    parcel.setDataPosition(start);
    EXPECT_FALSE(parcel.readRange<std::vector<std::string>>());
    EXPECT_EQ(parcel.dataPosition(), start);
    std::vector<std::string> result;
    EXPECT_FALSE(parcel.readRangeInplace(result));
    EXPECT_EQ(parcel.dataPosition(), start);
    EXPECT_EQ(parcel.readUint32(), 2u);
}

TEST(ParcelRange, TooBigToWriteThrows) {
    Parcel parcel;
    auto numbers = std::views::iota(0u, UINT_MAX);
    EXPECT_THROW(parcel.writeRange(numbers), std::length_error);
    auto strings =
        numbers | std::views::transform([](unsigned) { return std::string(); });
    EXPECT_THROW(parcel.writeRange(strings), std::length_error);
    EXPECT_EQ(parcel.size(), 0u);
}
