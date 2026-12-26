CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

all: watch_bug

watch_bug: watch_bug.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f watch_bug

.PHONY: all clean
