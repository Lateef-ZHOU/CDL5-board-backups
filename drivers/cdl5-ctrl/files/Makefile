obj-m := cdl5-ctrl.o

all:
	$(MAKE) -C $(KERNEL_SRC) M=$(CURDIR) modules

modules_install clean:
	$(MAKE) -C $(KERNEL_SRC) M=$(CURDIR) $@

.PHONY: all modules_install clean
