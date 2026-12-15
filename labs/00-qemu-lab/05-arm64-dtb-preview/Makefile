HOST_CC  = gcc
ARM64_CC = aarch64-linux-gnu-gcc
CFLAGS   = -g -O0 -Wall -Wextra

all: hello_x86 hello_arm64

hello_x86: hello_arch.c
	$(HOST_CC) $(CFLAGS) -o $@ $<

hello_arm64: hello_arch.c
	$(ARM64_CC) $(CFLAGS) -o $@ $<

dtb:
	lab-vm dump-arm64-dtb ./virt.dts

clean:
	rm -f hello_x86 hello_arm64 virt.dtb virt.dts

.PHONY: all dtb clean
