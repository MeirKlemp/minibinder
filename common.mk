# common.mk - settings shared by the minibinder userspace builds
# (libminibinder/, libminibinder_old/, tests/, samples/ and samples_old/).
#
#   libminibinder/      the library, written in C++
#   libminibinder_old/  the original C library, kept for reference
#   samples/            C++ sample programs, linked against libminibinder
#   samples_old/        the original C samples, linked against
#                       libminibinder_old (as is tests/, until it is ported)
#
# Include it from a subdirectory Makefile, after working out where that
# Makefile lives:
#
#     SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
#     include $(SELF_DIR)/../common.mk
#
# Program directories set one of these before including, to pull in the
# rules that build every source file into a standalone binary of the same
# name:
#
#   MINIB_PROGRAMS := y      every .c, linked against libminibinder_old
#                            (tests/, samples_old/)
#   MINIB_CXX_PROGRAMS := y  every .cpp, linked against libminibinder
#                            (samples/)
#
# The library directories set neither and build themselves.
#
# Programs are linked fully static by default; "make STATIC=n" links libc
# and libstdc++ dynamically instead (libminibinder itself is always linked
# from its static archive).
#
# CC, CXX, AR, CFLAGS, CXXFLAGS, CPPFLAGS, LDFLAGS and LDLIBS belong to
# whoever runs make and may be overridden freely. Flags the project is not willing to lose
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

ifeq ($(MINIB_CXX_PROGRAMS),y)

STATIC ?= y

# libminibinder headers are included as <minibinder/Foo.h>.
CPPFLAGS += -I$(LIB_DIR)/include
# Name the archive explicitly so the .so sitting next to it is never picked,
# whatever STATIC says.
LDLIBS   += $(STATIC_LIB) -pthread

SRCS  := $(wildcard $(SELF_DIR)/*.cpp)
PROGS := $(basename $(SRCS))
DEPS  := $(addsuffix .d,$(PROGS))

ifeq ($(STATIC),y)
LDFLAGS += -static
# A static C++ link needs libstdc++.a, which most distros package separately.
# Without it the linker only says "cannot find -lstdc++"; say what to do.
# Only checked when there is something to link.
ifneq ($(SRCS),)
ifneq ($(MAKECMDGOALS),clean)
ifeq ($(findstring /,$(shell $(CXX) -print-file-name=libstdc++.a)),)
$(error static C++ link needs libstdc++.a: install libstdc++-static \
        (Fedora) or build with STATIC=n)
endif
endif
endif
endif

.PHONY: all clean FORCE

ifeq ($(SRCS),)
all:
	@echo "$(notdir $(SELF_DIR)): no .cpp sources yet, nothing to build"
else
all: $(PROGS)
endif

$(PROGS): %: %.cpp $(STATIC_LIB)
	$(CXX) $(ALL_CXXFLAGS) $(CPPFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

# Same FORCE trick as above, delegating to libminibinder/Makefile.
$(STATIC_LIB): FORCE
	$(MAKE) -C $(LIB_DIR)

FORCE:

clean:
	$(RM) $(PROGS) $(DEPS)

-include $(DEPS)

endif
