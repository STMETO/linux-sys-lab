CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

.PHONY: all clean

all: packet_trace

packet_trace: packet_trace.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f packet_trace
