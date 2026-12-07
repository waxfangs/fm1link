.RECIPEPREFIX = >
CC     ?= gcc
CFLAGS ?= -O2
CFLAGS += -Wall -std=gnu99 $(shell sdl2-config --cflags)
LDLIBS  = $(shell sdl2-config --libs) -lm
ifeq ($(shell uname -m),aarch64)
CFLAGS += -mcpu=cortex-a53
endif

SRC = main.c midi.c

fm1link: $(SRC) midi.h
> $(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

port: fm1link
> rm -rf dist && mkdir -p dist/ports/fm1link
> cp FM1Link.sh FM1Link.sh.keys dist/ports/
> cp fm1link controls.cfg README.txt dist/ports/fm1link/
> chmod +x dist/ports/FM1Link.sh dist/ports/fm1link/fm1link

clean:
> rm -rf fm1link dist

.PHONY: port clean
