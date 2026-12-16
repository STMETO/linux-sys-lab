CC     ?= gcc
CFLAGS := -g -O0 -Wall -Wextra -I../libs/core -I../libs/codec

demo_app: main.o ../libs/codec/libcodec.a ../libs/core/libcore.a
	$(CC) main.o ../libs/codec/libcodec.a ../libs/core/libcore.a -o $@

main.o: main.c ../libs/codec/codec.h ../libs/core/core.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f main.o demo_app

.PHONY: clean
