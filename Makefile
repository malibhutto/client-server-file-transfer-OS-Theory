CC=gcc
CFLAGS=-Wall -Wextra -Wpedantic -O2
LDFLAGS=-pthread

all: server client

server: server.c
	$(CC) $(CFLAGS) server.c -o server $(LDFLAGS)

client: client.c
	$(CC) $(CFLAGS) client.c -o client

clean:
	rm -f server client *.o *.out
