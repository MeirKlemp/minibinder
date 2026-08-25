# libminibinder - userspace wrapper around the minibinder uapi

SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
include $(SELF_DIR)/../common.mk

# Library version. Bump MAJOR on an ABI break, MINOR on additions,
# PATCH on fixes; MAJOR is what ends up in the soname.
VERSION_MAJOR := 0
VERSION_MINOR := 1
VERSION_PATCH := 0
VERSION       := $(VERSION_MAJOR).$(VERSION_MINOR).$(VERSION_PATCH)

# Only MINIB_API symbols are exported from the shared object.
LOCAL_CFLAGS := -fPIC -fvisibility=hidden

SRCS := lib.c
OBJS := $(SRCS:.c=.o)
DEPS := $(OBJS:.o=.d)

# libminibinder.so -> libminibinder.so.0 -> libminibinder.so.0.1.0
SONAME     := libminibinder.so.$(VERSION_MAJOR)
SHARED_LIB := $(LIB_DIR)/libminibinder.so.$(VERSION)
SHARED_SO  := $(LIB_DIR)/$(SONAME)
SHARED_DEV := $(LIB_DIR)/libminibinder.so

.PHONY: all version clean

all: $(STATIC_LIB) $(SHARED_DEV)

version:
	@echo $(VERSION)

$(STATIC_LIB): $(OBJS)
	$(AR) rcs $@ $^

$(SHARED_LIB): $(OBJS)
	$(CC) -shared -Wl,-soname,$(SONAME) $(LDFLAGS) -o $@ $^

# Runtime link name, then the -lminibinder development symlink.
$(SHARED_SO): $(SHARED_LIB)
	ln -sf $(notdir $<) $@

$(SHARED_DEV): $(SHARED_SO)
	ln -sf $(notdir $<) $@

%.o: %.c
	$(CC) $(ALL_CFLAGS) $(CPPFLAGS) -c $< -o $@

clean:
	$(RM) $(OBJS) $(DEPS) $(STATIC_LIB) $(SHARED_DEV) $(SHARED_SO) $(SHARED_LIB)

-include $(DEPS)
