CC      = gcc
CFLAGS  = -g -O0 -Wall -Wextra
TARGET  = sensor_stats

all: $(TARGET)

$(TARGET): sensor_stats.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean
