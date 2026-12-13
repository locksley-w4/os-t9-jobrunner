CC     = gcc
CFLAGS = -Wall -pthread

all: server worker client

server: src/server.c src/jobs.c src/shed.c src/common.c src/*.h
	$(CC) $(CFLAGS) -o server src/server.c src/jobs.c src/shed.c src/common.c

worker: src/worker.c src/common.c src/*.h
	$(CC) $(CFLAGS) -o worker src/worker.c src/common.c

client: src/client.c src/common.c src/*.h
	$(CC) $(CFLAGS) -o client src/client.c src/common.c

clean:
	rm -f server worker client

.PHONY: all clean
