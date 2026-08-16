obj-m += minibinder.o

minibinder-objs := main.o

# Directory this Makefile lives in, so paths do not depend on the caller's cwd.
MKFILE_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

# Kernel tree to build against. Override on the command line or in the
# environment, e.g.:
#   make KDIR=/lib/modules/$(shell uname -r)/build
KDIR ?= $(MKFILE_DIR)/../../linux

.PHONY: all clean modules_install

all:
	$(MAKE) -C $(KDIR) M=$(MKFILE_DIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(MKFILE_DIR) clean

modules_install:
	$(MAKE) -C $(KDIR) M=$(MKFILE_DIR) modules_install
