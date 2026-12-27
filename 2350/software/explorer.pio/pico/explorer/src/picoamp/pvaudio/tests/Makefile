# Host test for the PicoVerse Audio Engine.
#   make FATFS=<no-OS-FatFS-SD-SDIO-SPI-RPi-Pico>/src MP3=<picomp3lib>/src ASSETS=<test audio dir> run
.DEFAULT_GOAL := host_pva
FATFS  ?= ../../../../lib/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico/src
MP3    ?= ../../../../lib/picomp3lib/src
ASSETS ?= assets

CFLAGS = -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -DPVA_HOST \
         -I.. -I../tjpgd -Ihostinc -I$(FATFS)/include -I$(FATFS)/ff15/source -I$(MP3) -I../helixaac

PVA    = ../pva_sonos.c ../pva_media.c ../pva_window.c ../pva_engine.c ../pva_decode.c ../pva_net.c ../pva_esp.c ../pva_dir.c ../pva_eq.c ../pva_viz.c ../pva_json.c ../pva_web.c ../pva_cfg.c ../pva_clock.c ../pva_news.c ../pva_news_cat.c ../pva_markets.c ../pva_markets_cat.c ../pva_art.c ../pva_art_defaults.c ../pva_pics.c ../pva_cover.c ../pva_game.c ../tjpgd/tjpgd.c
FATSRC = $(FATFS)/ff15/source/ff.c $(FATFS)/ff15/source/ffunicode.c $(FATFS)/ff15/source/ffsystem.c
MP3SRC = $(filter-out $(MP3)/buffers.c,$(wildcard $(MP3)/*.c))
AACSRC = $(wildcard ../helixaac/*.c)

# the Helix AAC decoder: its plain-C paths (-DARDUINO), its memory from pva_decode.c
aac.a: $(AACSRC)
	rm -f aac_*.o
	for f in $(AACSRC); do $(CC) -O2 -w -DARDUINO -I../helixaac -c $$f -o aac_$$(basename $$f .c).o || exit 1; done
	ar rcs $@ aac_*.o

# same FatFS configuration as the firmware, plus f_chmod() for building the test image
hostinc/ffconf.h: $(FATFS)/include/ffconf.h
	mkdir -p hostinc
	sed 's/^#define FF_USE_CHMOD.*/#define FF_USE_CHMOD 1/' $< > $@

buffers.o: $(MP3)/buffers.c hostinc/ffconf.h
	$(CC) $(CFLAGS) -w -DMPDEC_ALLOCATOR=pva_mp3_alloc -include ../pva_mp3_alloc.h -c $< -o $@

host_pva: hostinc/ffconf.h host_pva.c host_hal.c host_esp.c buffers.o aac.a $(PVA) ../pva_proto.h ../pva_internal.h
	$(CC) $(CFLAGS) -o $@ host_pva.c host_hal.c host_esp.c buffers.o $(PVA) $(FATSRC) $(MP3SRC) aac.a -w -lm

# the USB cable end to end: the engine's link over a pty to PicoAmp for Windows' test build, which
# fetches a file from a local web server (plain and as https).
#   make usb_e2e && ./usb_e2e <win-picoamp>/build/picoamp_test <its config dir> localhost <port> /<file> <its size>
usb_e2e: usb_e2e.c ../pva_usb.c ../pva_esp.c ../pva_internal.h hostinc/ffconf.h
	$(CC) $(CFLAGS) -o $@ usb_e2e.c ../pva_usb.c ../pva_esp.c

run: host_pva
	./host_pva $(ASSETS)

clean:
	rm -rf host_pva buffers.o pva_test.img hostinc

# the game link end to end: PVA_C_GAME (pva_game.c) over the cable to PicoAmp for Windows' test
# build, which drives a stand-in for openMSX.
#   make game_e2e && ./game_e2e <win-picoamp>/build/picoamp_test <its config dir> <openMSX log>
game_e2e: game_e2e.c ../pva_game.c ../pva_usb.c ../pva_esp.c ../pva_internal.h ../pva_proto.h hostinc/ffconf.h
	$(CC) $(CFLAGS) -o $@ game_e2e.c ../pva_game.c ../pva_usb.c ../pva_esp.c
