CFLAGS = -Wall -Wextra -Wpedantic -Werror -g
CC = clang
LDFLAGS = -lpthread

.PHONY: clean

all: a2q1

a2q1: main.o
	$(CC) $(CFLAGS) -o a2q1 main.o $(LDFLAGS)

main.o: main.c
	$(CC) $(CFLAGS) -c main.c

clean:
	rm -f a2q1 *.o
