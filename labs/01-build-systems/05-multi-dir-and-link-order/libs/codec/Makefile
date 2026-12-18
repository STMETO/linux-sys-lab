CC     ?= gcc
AR     ?= ar
CFLAGS ?= -g -O0 -Wall -Wextra

libcodec.a: codec.o
	$(AR) rcs $@ $^

codec.o: codec.c codec.h ../core/core.h
	$(CC) $(CFLAGS) -I. -I../core -c $< -o $@

clean:
	rm -f codec.o libcodec.a

.PHONY: clean
