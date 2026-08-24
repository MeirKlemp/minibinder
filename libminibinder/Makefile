# libminibinder - userspace wrapper around the minibinder uapi

LIB_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
TOP_DIR  ?= $(LIB_DIR)/..
UAPI_DIR ?= $(TOP_DIR)/include

# Library version. Bump MAJOR on an ABI break, MINOR on additions,
# PATCH on fixes; MAJOR is what ends up in the soname.
VERSION_MAJOR := 0
VERSION_MINOR := 1
VERSION_PATCH := 0
VERSION       := $(VERSION_MAJOR).$(VERSION_MINOR).$(VERSION_PATCH)

CC       ?= gcc
AR       ?= ar
CFLAGS   ?= -O2 -g -Wall -Wextra
CPPFLAGS += -I$(LIB_DIR)/include -I$(UAPI_DIR)

# Only MINIB_API symbols are exported from the shared object.
ALL_CFLAGS := $(CFLAGS) -fPIC -fvisibility=hidden

SRCS := lib.c
OBJS := $(SRCS:.c=.o)

# libminibinder.so -> libminibinder.so.0 -> libminibinder.so.0.1.0
SONAME     := libminibinder.so.$(VERSION_MAJOR)
SHARED_LIB := $(LIB_DIR)/libminibinder.so.$(VERSION)
SHARED_SO  := $(LIB_DIR)/$(SONAME)
SHARED_DEV := $(LIB_DIR)/libminibinder.so
STATIC_LIB := $(LIB_DIR)/libminibinder.a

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
	$(RM) $(OBJS) $(STATIC_LIB) $(SHARED_DEV) $(SHARED_SO) $(SHARED_LIB)
