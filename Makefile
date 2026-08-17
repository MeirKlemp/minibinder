MKFILE_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

ifneq ($(KERNELRELEASE),)
# kbuild pass
obj-m += minibinder.o
minibinder-objs := main.o
ccflags-y += -I$(src)/include

else
# normal make pass

KDIR ?= $(MKFILE_DIR)../../linux

.PHONY: all modules clean modules_install

all: modules $(PING)

modules:
	$(MAKE) -C $(KDIR) M=$(MKFILE_DIR) modules

$(PING): $(MKFILE_DIR)test/ping.c
	$(CC) -static -I$(MKFILE_DIR)include $< -o $@

test/ping: $(PING) ;

clean:
	$(MAKE) -C $(KDIR) M=$(MKFILE_DIR) clean

modules_install:
	$(MAKE) -C $(KDIR) M=$(MKFILE_DIR) modules_install
endif
