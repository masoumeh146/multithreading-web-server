CC      = gcc
CFLAGS  = -std=c11 -D_GNU_SOURCE -Wall -Wextra -O2 -pthread
SRCS    = wserver.c http.c queue.c cache.c stats.c
HDRS    = http.h queue.h cache.h stats.h

all: wserver

wserver: $(SRCS) $(HDRS)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

tsan: $(SRCS) $(HDRS)
	$(CC) $(CFLAGS) -O1 -g -fsanitize=thread -o wserver-tsan $(SRCS)

clean:
	rm -f wserver wserver-tsan

.PHONY: all tsan clean
