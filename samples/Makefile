# minibinder userspace samples
#
# Each .c here builds into a standalone program linked against
# libminibinder. The rules live in ../common.mk, so adding a sample is
# just adding a .c file.

SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

MINIB_PROGRAMS := y
include $(SELF_DIR)/../common.mk
