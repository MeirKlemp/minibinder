# libminibinder_old - the original C wrapper around the minibinder uapi.
#
# Kept as a reference while libminibinder/ is rewritten in C++, and because
# tests/ and samples/ still link against it. Only the static archive is
# built: that is all the -static test programs need.

SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
include $(SELF_DIR)/../common.mk

CPPFLAGS += -I$(OLD_LIB_DIR)/include

SRCS := $(wildcard $(SELF_DIR)/*.c)
OBJS := $(SRCS:.c=.o)
DEPS := $(OBJS:.o=.d)

.PHONY: all clean

all: $(OLD_STATIC_LIB)

$(OLD_STATIC_LIB): $(OBJS)
	$(AR) rcs $@ $^

%.o: %.c
	$(CC) $(ALL_CFLAGS) $(CPPFLAGS) -c $< -o $@

clean:
	$(RM) $(OBJS) $(DEPS) $(OLD_STATIC_LIB)

-include $(DEPS)
