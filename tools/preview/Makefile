# Build the PC preview of the radio sound:  make -C tools/preview
ROOT := ../..
CFLAGS ?= -O2 -Wall -Wextra
CFLAGS += -I$(ROOT)/main -I$(ROOT)/components/minimp3

radio_preview: radio_preview.c $(ROOT)/main/radio_dsp.c $(ROOT)/main/radio_dsp.h $(ROOT)/main/config.h
	$(CC) $(CFLAGS) -o $@ radio_preview.c $(ROOT)/main/radio_dsp.c -lm

clean:
	rm -f radio_preview
