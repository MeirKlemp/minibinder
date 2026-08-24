# minibinder userspace tests
#
# Each .c here is a standalone program linked against libminibinder.

TESTS_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
TOP_DIR   ?= $(TESTS_DIR)/..
LIB_DIR   ?= $(TOP_DIR)/libminibinder

CC       ?= gcc
CFLAGS   ?= -O2 -g -Wall -Wextra
CPPFLAGS += -I$(LIB_DIR)/include
LDFLAGS  += -static -L$(LIB_DIR)
LDLIBS   += -lminibinder

SRCS  := $(wildcard $(TESTS_DIR)/*.c)
TESTS := $(basename $(SRCS))

.PHONY: all clean

all: $(TESTS)

$(TESTS): %: %.c $(LIB_DIR)/libminibinder.a
	$(CC) $(CFLAGS) $(CPPFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

$(LIB_DIR)/libminibinder.a:
	$(MAKE) -C $(LIB_DIR)

clean:
	$(RM) $(TESTS)
