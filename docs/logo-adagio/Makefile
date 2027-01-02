# make         writes the logo: logo-adagio.svg
# make clean   removes the program
#
# XDEV_SVG is the folder of xDev-SVG with its library built

CC       := $(shell command -v gcc || command -v clang || command -v cc)
CFLAGS   := -O2 -std=c11 -Wall -Wextra
XDEV_SVG ?= ../../../../xDev/xDev-SVG

ifneq ($(findstring _NT,$(shell uname -s)),)
   EXE = .exe
endif

LOGO = ./logo-adagio$(EXE)

all: logo-adagio.svg

logo-adagio.svg: $(LOGO)
	$(LOGO) $@

$(LOGO): logo-adagio.c $(XDEV_SVG)/lib/libxdev-svg.a
	$(CC) $(CFLAGS) -I$(XDEV_SVG)/include $< -o $@ -L$(XDEV_SVG)/lib -lxdev-svg -lm

clean:
	rm -f logo-adagio$(EXE)

.PHONY: all clean
