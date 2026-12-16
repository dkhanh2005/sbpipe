
KDIR ?= $(HOME)/linux-5.15.163

obj-m += sbpipe.o

PWD := $(shell pwd)

.PHONY: all clean test

# Build kernel module
all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

# Build all test programs
test:
	$(MAKE) -C tests

# Clean module and test binaries
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	$(MAKE) -C tests clean
