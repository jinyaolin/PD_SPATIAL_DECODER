# Makefile for Pure Data external

PD_DIR = ./pure-data
PD_SRC = $(PD_DIR)/src

CC = cc
CFLAGS = -DPD -O2 -Wall -Wextra -Wshadow -Wstrict-prototypes \
         -Wno-unused -Wno-parentheses -Wno-switch \
         -I$(PD_SRC)

LDFLAGS = -bundle -undefined suppress -flat_namespace
EXTENSION = pd_darwin

ALL_TARGETS = mycounter.$(EXTENSION) netss~.$(EXTENSION) netrr~.$(EXTENSION) binaural.$(EXTENSION) vbap.$(EXTENSION) wfs.$(EXTENSION) vbip.$(EXTENSION) ambi.$(EXTENSION) midikeyboard.$(EXTENSION)

all: $(ALL_TARGETS)

mycounter.$(EXTENSION): mycounter.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

netss~.$(EXTENSION): netss.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

netrr~.$(EXTENSION): netrr.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

binaural.$(EXTENSION): binaural.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vbap.$(EXTENSION): vbap.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

vbip.$(EXTENSION): vbip.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

wfs.$(EXTENSION): wfs.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

ambi.$(EXTENSION): ambi.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

midikeyboard.pd_darwin: midikeyboard.c
	$(CC) $(CFLAGS) -o midikeyboard.pd_darwin midikeyboard.c $(LDFLAGS)

clean:
	rm -f $(ALL_TARGETS)

.PHONY: all clean

.PHONY: all clean
