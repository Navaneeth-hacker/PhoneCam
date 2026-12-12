CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -pthread

all: phonecam-receiver

phonecam-receiver: phonecam-receiver.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f phonecam-receiver

.PHONY: all clean
