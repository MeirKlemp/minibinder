# libminibinder - userspace wrapper around the minibinder uapi, in C++.
#
# Every .cpp in this directory is part of the library; adding a source is
# just adding a file. All headers live in include/minibinder/ and are
# included as <minibinder/Foo.h>, by the library and its users alike.

SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
include $(SELF_DIR)/../common.mk

# Library version. Bump MAJOR on an ABI break, MINOR on additions,
# PATCH on fixes; MAJOR is what ends up in the soname.
VERSION_MAJOR := 0
VERSION_MINOR := 1
VERSION_PATCH := 0
VERSION       := $(VERSION_MAJOR).$(VERSION_MINOR).$(VERSION_PATCH)

CPPFLAGS += -I$(LIB_DIR)/include

# Only symbols explicitly marked visibility("default") are exported from
# the shared object.
LOCAL_CXXFLAGS := -fPIC -fvisibility=hidden -fvisibility-inlines-hidden

SRCS := $(wildcard $(SELF_DIR)/*.cpp)
OBJS := $(SRCS:.cpp=.o)
DEPS := $(OBJS:.o=.d)

# libminibinder.so -> libminibinder.so.0 -> libminibinder.so.0.1.0
SONAME     := libminibinder.so.$(VERSION_MAJOR)
SHARED_LIB := $(LIB_DIR)/libminibinder.so.$(VERSION)
SHARED_SO  := $(LIB_DIR)/$(SONAME)
SHARED_DEV := $(LIB_DIR)/libminibinder.so

.PHONY: all version clean

ifeq ($(SRCS),)
# Nothing to archive or link yet; don't fail the whole tree over it.
all:
	@echo "libminibinder: no .cpp sources yet, nothing to build"
else
all: $(STATIC_LIB) $(SHARED_DEV)
endif

version:
	@echo $(VERSION)

$(STATIC_LIB): $(OBJS)
	$(AR) rcs $@ $^

# Link with the C++ driver so libstdc++ is pulled in.
$(SHARED_LIB): $(OBJS)
	$(CXX) -shared -Wl,-soname,$(SONAME) $(LDFLAGS) -o $@ $^

# Runtime link name, then the -lminibinder development symlink.
$(SHARED_SO): $(SHARED_LIB)
	ln -sf $(notdir $<) $@

$(SHARED_DEV): $(SHARED_SO)
	ln -sf $(notdir $<) $@

%.o: %.cpp
	$(CXX) $(ALL_CXXFLAGS) $(CPPFLAGS) -c $< -o $@

clean:
	$(RM) $(OBJS) $(DEPS) $(STATIC_LIB) $(SHARED_DEV) $(SHARED_SO) $(SHARED_LIB)

-include $(DEPS)
