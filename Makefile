CFLAGS = -std=c23 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Iinc

all: main

main: src/*.c src/arithmetic/*.c inc/*.h inc/arithmetic/*.h
	gcc $(CFLAGS) -o $@ src/*.c src/arithmetic/*.c

debug: CFLAGS += -g -fsanitize=address,undefined
debug: clean main

clean:
	rm -f main
