CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -O2 -g
COMMON  = common/proto.c
SERVER_SRC = server/server.c server/game.c server/account.c server/logger.c server/sha256.c $(COMMON)
INC     = -Icommon -Iserver

all: bin/server bin/client bin/spectator

bin:
	mkdir -p bin

bin/server: $(SERVER_SRC) $(wildcard server/*.h common/*.h) | bin
	$(CC) $(CFLAGS) $(INC) -o $@ $(SERVER_SRC) -lpthread

bin/client: client/client.c $(COMMON) common/proto.h | bin
	$(CC) $(CFLAGS) -Icommon -o $@ client/client.c $(COMMON)

bin/spectator: client/spectator.c | bin
	$(CC) $(CFLAGS) -o $@ client/spectator.c

clean:
	rm -rf bin

.PHONY: all clean
