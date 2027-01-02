# Adagio: the library lib/libadagio.a
#
#    make            builds the library
#    make test       builds and runs bin/test-memory
#    make clean      removes the folders obj, lib and bin
#
# The programs for the console are built with make -C tools, and the program
# with a window with make -C desktop.

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------

ifneq ($(findstring _NT,$(shell uname -s)),)
   EXE  = .exe
   LIBS = -lshell32
endif

# ---------------------------------------------------------------------------
# Compiler and flags
# ---------------------------------------------------------------------------

CC      := $(shell command -v gcc || command -v clang || command -v cc)
AR       = ar
CFLAGS  := -O2 -std=c11 -Wall -Wextra
OPTIONS  = -Iinclude

# ---------------------------------------------------------------------------
# Files
# ---------------------------------------------------------------------------

LIBRARY  = lib/libadagio.a
OBJECTS  = $(patsubst src/%.c,obj/%.o,$(wildcard src/*.c))
TESTS    = bin/test-memory$(EXE)

# ---------------------------------------------------------------------------
# Rules
# ---------------------------------------------------------------------------

all: $(LIBRARY)

$(LIBRARY): $(OBJECTS)
	@mkdir -p lib
	rm -f $@
	$(AR) rcs $@ $(OBJECTS)

obj/%.o: src/%.c Makefile
	@mkdir -p obj
	$(CC) $(CFLAGS) -MMD -MP $(OPTIONS) -c $< -o $@

bin/%$(EXE): tests/%.c $(LIBRARY)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(OPTIONS) $< -o $@ -Llib -ladagio $(LIBS)

test: $(TESTS)
	$(TESTS) obj/test-memory.txt

clean:
	@rm -rf obj lib bin

-include $(OBJECTS:.o=.d)

.PHONY: all test clean
