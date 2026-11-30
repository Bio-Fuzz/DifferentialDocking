CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += -std=gnu11 -D_GNU_SOURCE -Iinclude
LDLIBS  += -lm

SRC := $(wildcard src/*.c)
OBJ := $(SRC:src/%.c=build/%.o)
DBG := $(SRC:src/%.c=build/debug/%.o)

all: diff-dock

diff-dock: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

# make debug: ASan + UBSan build, written to diff-dock-debug.
debug: diff-dock-debug
diff-dock-debug: CFLAGS := -O0 -g -fsanitize=address,undefined -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -Iinclude
diff-dock-debug: $(DBG)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c include/diff-dock.h | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/debug/%.o: src/%.c include/diff-dock.h | build/debug
	$(CC) $(CFLAGS) -c -o $@ $<

build build/debug:
	mkdir -p $@

clean:
	rm -rf build diff-dock diff-dock-debug

.PHONY: all debug clean
