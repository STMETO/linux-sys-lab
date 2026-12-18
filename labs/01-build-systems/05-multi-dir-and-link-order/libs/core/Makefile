CC     ?= gcc
AR     ?= ar
CFLAGS ?= -g -O0 -Wall -Wextra

libcore.a: log.o checksum.o
	$(AR) rcs $@ $^

%.o: %.c core.h
	$(CC) $(CFLAGS) -I. -c $< -o $@

clean:
	rm -f log.o checksum.o libcore.a

.PHONY: clean
