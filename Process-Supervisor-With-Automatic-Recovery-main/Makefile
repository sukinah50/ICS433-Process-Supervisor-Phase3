# Process Supervisor - Makefile                   Owner: Rayhanah
CC      = gcc
CFLAGS  = -Wall -Wextra -g -Iinclude -pthread   # -pthread: Phase 3 threads + semaphores

SRC     = $(wildcard src/*.c)
OBJ     = $(patsubst src/%.c,build/%.o,$(SRC))
HDR     = $(wildcard include/*.h)

TEST_PROGS = normal_exit fail_exit crash long_running
TEST_BINS  = $(addprefix bin/,$(TEST_PROGS))

all: bin/supervisor $(TEST_BINS) | logs

bin/supervisor: $(OBJ) | bin
	$(CC) $(CFLAGS) -o $@ $^

build/%.o: src/%.c $(HDR) | build
	$(CC) $(CFLAGS) -c $< -o $@

bin/%: tests/programs/%.c | bin
	$(CC) $(CFLAGS) -o $@ $<

bin build logs:
	mkdir -p $@

run: all
	./bin/supervisor config/supervisor.conf

clean:
	rm -rf bin build logs

.PHONY: all run clean
