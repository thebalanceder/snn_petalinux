obj-m += snn_driver.o

KERNEL_SRC ?= /lib/modules/$(shell uname -r)/build
KBUILD_OUTPUT ?=

all: modules

modules:
	$(MAKE) -C $(KERNEL_SRC) M=$(PWD) O=$(KBUILD_OUTPUT) \
		CC="${CC}" LD="${LD}" AR="${AR}" \
		OBJCOPY="${OBJCOPY}" STRIP="${STRIP}" \
		modules

modules_install:
	$(MAKE) -C $(KERNEL_SRC) M=$(PWD) O=$(KBUILD_OUTPUT) \
		DEPMOD=echo MODLIB=$(MODLIB) \
		modules_install

snn_test: snn_test.c snn_driver.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ snn_test.c

clean:
	$(MAKE) -C $(KERNEL_SRC) M=$(PWD) O=$(KBUILD_OUTPUT) clean
	rm -f snn_test
