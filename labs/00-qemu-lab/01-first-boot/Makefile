CC      = gcc
CFLAGS  = -g -O0 -Wall -Wextra
TARGET  = env_probe

all: $(TARGET)

$(TARGET): env_probe.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET) run_log.txt

.PHONY: all clean
