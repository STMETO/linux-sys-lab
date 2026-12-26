CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

all: frame_inspect

frame_inspect: frame_inspect.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f frame_inspect

.PHONY: all clean
