# minibinder top-level build
#
#   make            build driver, library and tests
#   make driver     out-of-tree kernel module (driver/)
#   make lib        libminibinder, C++ (libminibinder/)
#   make lib-old    the original C library (libminibinder_old/), which
#                   tests/ and samples_old/ still link against
#   make tests      userspace test programs (tests/)
#   make samples    C++ sample programs (samples/), STATIC=n to link
#                   libc/libstdc++ dynamically
#   make samples-old the original C samples (samples_old/)
#   make cc         regenerate compile_commands.json for clangd/editors
#   make check-format   clang-format + checkpatch.pl over driver/ and userspace
#   make format         reformat all C sources in place (clang-format)
#   make install-hooks  point git at scripts/hooks (pre-commit format check)
#
# Override the kernel tree with KDIR=/path/to/linux.

TOP_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

KDIR    ?= $(TOP_DIR)/../../linux

DRIVER_DIR := $(TOP_DIR)/driver
LIB_DIR    := $(TOP_DIR)/libminibinder
OLD_LIB_DIR := $(TOP_DIR)/libminibinder_old
TESTS_DIR  := $(TOP_DIR)/tests
SAMPLES_DIR  := $(TOP_DIR)/samples
OLD_SAMPLES_DIR := $(TOP_DIR)/samples_old

# Directory layout for the userspace builds lives in common.mk, which the
# sub-makes include directly; nothing needs exporting here.

.PHONY: all driver modules lib lib-old tests samples samples-old clean \
	modules_install cc \
	check-format format install-hooks

all: driver lib lib-old tests samples samples-old

driver modules:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) modules

lib:
	$(MAKE) -C $(LIB_DIR)

lib-old:
	$(MAKE) -C $(OLD_LIB_DIR)

tests: lib-old
	$(MAKE) -C $(TESTS_DIR)

samples: lib
	$(MAKE) -C $(SAMPLES_DIR)

samples-old: lib-old
	$(MAKE) -C $(OLD_SAMPLES_DIR)

# clangd reads compile_commands.json from the top of the tree. The driver
# half is recovered from Kbuild's .cmd files, so the module must have been
# built at least once before this will work.
cc: driver
	$(TOP_DIR)/scripts/gen-compile-commands.py $(KDIR)

# Both halves of the tree are checked against their own style: kernel style
# for driver/ and include/uapi/, the 4-space style for libminibinder/,
# libminibinder_old/, tests/, samples/ and samples_old/. KDIR is where checkpatch.pl is found.
check-format:
	KDIR=$(KDIR) $(TOP_DIR)/scripts/check-format.sh

format:
	$(TOP_DIR)/scripts/check-format.sh --fix

install-hooks:
	git -C $(TOP_DIR) config core.hooksPath scripts/hooks
	@echo "git hooks installed from scripts/hooks"

modules_install:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) modules_install

clean:
	$(MAKE) -C $(KDIR) M=$(DRIVER_DIR) clean
	$(MAKE) -C $(LIB_DIR) clean
	$(MAKE) -C $(OLD_LIB_DIR) clean
	$(MAKE) -C $(TESTS_DIR) clean
	$(MAKE) -C $(SAMPLES_DIR) clean
	$(MAKE) -C $(OLD_SAMPLES_DIR) clean
