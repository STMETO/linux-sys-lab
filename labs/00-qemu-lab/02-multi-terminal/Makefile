CC      = gcc
CFLAGS  = -g -O0 -Wall -Wextra
TARGET  = heartbeat

all: $(TARGET)

$(TARGET): heartbeat.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean
