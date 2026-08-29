# minibinder top-level build
#
#   make            build driver, library and tests
#   make driver     out-of-tree kernel module (driver/)
#   make lib        libminibinder (libminibinder/)
#   make tests      userspace test programs (tests/)
#   make samples    userspace samples programs (samples/)
#   make cc         regenerate compile_commands.json for clangd/editors
#
# Override the kernel tree with KDIR=/path/to/linux.

TOP_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

KDIR    ?= $(TOP_DIR)/../../linux

DRIVER_DIR := $(TOP_DIR)/driver
LIB_DIR    := $(TOP_DIR)/libminibinder
TESTS_DIR  := $(TOP_DIR)/tests
SAMPLES_DIR  := $(TOP_DIR)/samples

# Directory layout for the userspace builds lives in common.mk, which the
# sub-makes include directly; nothing needs exporting here.

.PHONY: all driver modules lib tests samples clean modules_install cc

all: driver lib tests samples

driver modules:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) modules

lib:
	$(MAKE) -C $(LIB_DIR)

tests: lib
	$(MAKE) -C $(TESTS_DIR)

samples: lib
	$(MAKE) -C $(SAMPLES_DIR)

# clangd reads compile_commands.json from the top of the tree. The driver
# half is recovered from Kbuild's .cmd files, so the module must have been
# built at least once before this will work.
cc: driver
	$(TOP_DIR)/scripts/gen-compile-commands.py $(KDIR)

modules_install:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) modules_install

clean:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) clean
	$(MAKE) -C $(LIB_DIR) clean
	$(MAKE) -C $(TESTS_DIR) clean
	$(MAKE) -C $(SAMPLES_DIR) clean
