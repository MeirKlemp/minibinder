# minibinder C++ samples
#
# Each .cpp here builds into a standalone program of the same name, linked
# against libminibinder. The rules live in ../common.mk, so adding a sample
# is just adding a .cpp file.
#
#   make            fully static binaries (needs libstdc++-static)
#   make STATIC=n   link libc/libstdc++ dynamically

SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

MINIB_CXX_PROGRAMS := y
include $(SELF_DIR)/../common.mk
