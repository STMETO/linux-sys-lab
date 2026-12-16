CC     ?= gcc
AR     ?= ar
CFLAGS := -g -O0 -Wall -Wextra -I. -I../core

libcodec.a: codec.o
	$(AR) rcs $@ $^

codec.o: codec.c codec.h ../core/core.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f codec.o libcodec.a

.PHONY: clean
