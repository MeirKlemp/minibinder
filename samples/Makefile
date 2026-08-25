# minibinder userspace samples
#
# Each .c here is a standalone program linked against libminibinder.

SAMPLES_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
TOP_DIR   ?= $(SAMPLES_DIR)/..
LIB_DIR   ?= $(TOP_DIR)/libminibinder

CC       ?= gcc
CFLAGS   ?= -O2 -g -Wall -Wextra
CPPFLAGS += -I$(LIB_DIR)/include
LDFLAGS  += -static -L$(LIB_DIR)
LDLIBS   += -lminibinder

SRCS  := $(wildcard $(SAMPLES_DIR)/*.c)
SAMPLES := $(basename $(SRCS))

.PHONY: all clean

all: $(SAMPLES)

$(SAMPLES): %: %.c $(LIB_DIR)/libminibinder.a
	$(CC) $(CFLAGS) $(CPPFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

$(LIB_DIR)/libminibinder.a:
	$(MAKE) -C $(LIB_DIR)

clean:
	$(RM) $(SAMPLES)
