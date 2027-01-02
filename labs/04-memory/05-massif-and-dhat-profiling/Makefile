CC      := gcc
CFLAGS  := -Wall -Wextra -g -O0

all: profile_demo

profile_demo: profile_demo.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f profile_demo massif.out massif.out.* massif.*.out dhat.out dhat.out.* dhat.*.out

.PHONY: all clean
