# minibinder top-level build
#
#   make            build driver, library and tests
#   make driver     out-of-tree kernel module (driver/)
#   make lib        libminibinder (libminibinder/)
#   make tests      userspace test programs (tests/)
#
# Override the kernel tree with KDIR=/path/to/linux.

TOP_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

KDIR    ?= $(TOP_DIR)/../../linux

DRIVER_DIR := $(TOP_DIR)/driver
LIB_DIR    := $(TOP_DIR)/libminibinder
TESTS_DIR  := $(TOP_DIR)/tests

# Shared with the userspace sub-makes.
export TOP_DIR
export LIB_DIR
export UAPI_DIR := $(TOP_DIR)/include

.PHONY: all driver modules lib tests clean modules_install

all: driver lib tests

driver modules:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) modules

lib:
	$(MAKE) -C $(LIB_DIR)

tests: lib
	$(MAKE) -C $(TESTS_DIR)

modules_install:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) modules_install

clean:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) clean
	$(MAKE) -C $(LIB_DIR) clean
	$(MAKE) -C $(TESTS_DIR) clean
