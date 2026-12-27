CC     := gcc
CFLAGS := -Wall -Wextra -g -O0 -pthread

all: deadlock_lab

deadlock_lab: deadlock_lab.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f deadlock_lab

.PHONY: all clean
