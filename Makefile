.PHONY: all clean

all: code

code: main.c buddy.c buddy.h utils.h
	gcc -o code main.c buddy.c -std=c99 -O2 -Wno-int-conversion

test: main.c buddy.c buddy.h utils.h
	gcc -o test main.c buddy.c -std=c99 -g -Wno-int-conversion

clean:
	rm -f code test *.o
