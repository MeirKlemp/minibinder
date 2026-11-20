# common.mk - settings shared by the minibinder userspace builds
# (libminibinder/, libminibinder_old/, tests/ and samples/).
#
#   libminibinder/      the library, written in C++
#   libminibinder_old/  the original C library, kept for reference; tests/ and
#                       samples/ still link against it until they are ported
#
# Include it from a subdirectory Makefile, after working out where that
# Makefile lives:
#
#     SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
#     include $(SELF_DIR)/../common.mk
#
# Set MINIB_PROGRAMS := y before including to also pull in the rules that
# build every .c in the directory into a standalone binary linked against
# libminibinder_old. That is what tests/ and samples/ want; the library
# directories leave it unset and build themselves.
#
# CC, CXX, AR, CFLAGS, CXXFLAGS, CPPFLAGS, LDFLAGS and LDLIBS belong to
# whoever runs make
# and may be overridden freely. Flags the project is not willing to lose
# live in WARNINGS and DEPFLAGS instead, so that "make CFLAGS=-O0" cannot
# quietly turn the warnings off.

# common.mk sits at the top of the tree, so its own directory is TOP_DIR.
TOP_DIR     := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
LIB_DIR     := $(TOP_DIR)/libminibinder
OLD_LIB_DIR := $(TOP_DIR)/libminibinder_old
UAPI_DIR    := $(TOP_DIR)/include

STATIC_LIB     := $(LIB_DIR)/libminibinder.a
OLD_STATIC_LIB := $(OLD_LIB_DIR)/libminibinder_old.a

CC  ?= gcc
CXX ?= g++
AR  ?= ar

CFLAGS   ?= -O2 -g
CXXFLAGS ?= -O2 -g
WARNINGS := -Wall -Wextra

# The C++ standard is part of the project, not a user knob. Keep it in sync
# with the -std=c++20 in .clangd and scripts/gen-compile-commands.py.
CXXSTD := -std=c++20

# -MMD writes a .d file recording which headers each output pulled in, so
# editing a header rebuilds what included it (the second M skips system
# headers). -MP adds an empty phony target per header, so deleting or
# renaming one does not wedge the build on a stale dependency.
DEPFLAGS := -MMD -MP

# Each directory adds its own library include path on top of this.
CPPFLAGS += -I$(UAPI_DIR)

# Recursively expanded on purpose: a sub-make may append to LOCAL_CFLAGS /
# LOCAL_CXXFLAGS after this file has been included.
ALL_CFLAGS   = $(WARNINGS) $(CFLAGS) $(DEPFLAGS) $(LOCAL_CFLAGS)
ALL_CXXFLAGS = $(CXXSTD) $(WARNINGS) $(CXXFLAGS) $(DEPFLAGS) $(LOCAL_CXXFLAGS)

# Every sub-make defines its own "all"; without this the first rule that
# happens to be reached would become the default goal.
.DEFAULT_GOAL := all

ifeq ($(MINIB_PROGRAMS),y)

CPPFLAGS += -I$(OLD_LIB_DIR)/include
LDFLAGS  += -static -L$(OLD_LIB_DIR)
LDLIBS   += -lminibinder_old

SRCS  := $(wildcard $(SELF_DIR)/*.c)
PROGS := $(basename $(SRCS))
DEPS  := $(addsuffix .d,$(PROGS))

.PHONY: all clean FORCE

all: $(PROGS)

$(PROGS): %: %.c $(OLD_STATIC_LIB)
	$(CC) $(ALL_CFLAGS) $(CPPFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

# Recursive make cannot see the library's own prerequisites, so always
# delegate and let libminibinder_old/Makefile decide whether to rebuild.
# FORCE rather than marking the .a phony: a phony target is never
# considered up to date, which would relink every program on every run.
# This way the sub-make always runs but the .a's timestamp only moves if
# it genuinely rebuilt, so the links stay incremental.
$(OLD_STATIC_LIB): FORCE
	$(MAKE) -C $(OLD_LIB_DIR)

FORCE:

clean:
	$(RM) $(PROGS) $(DEPS)

-include $(DEPS)

endif
