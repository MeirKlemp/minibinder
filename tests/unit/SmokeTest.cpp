#include "FakeDriver.h"

#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>

#include <gtest/gtest.h>

using namespace minibinder;

TEST(UnitSmoke, ParcelRoundTrip) {
    Parcel parcel;
    parcel.writeInt32(-5);
    parcel.writeString("hello");
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readInt32(), -5);
    EXPECT_EQ(parcel.readString(), "hello");
}

TEST(UnitSmoke, ParcelKeepsProxy) {
    FakeDriver::installOnce();
    auto proxy = Binder::at({ 7, MINIB_HANDLE });
    Parcel parcel;
    parcel.writeBinder(proxy);
    parcel.setDataPosition(0);
    EXPECT_EQ(parcel.readBinder(), proxy);
}
