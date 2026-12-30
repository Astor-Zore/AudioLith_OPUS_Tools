# wav2bin / bin2wav / loudness — Clover prompt sound tools
# static, self-contained (libopus + miniaudio), no runtime deps

OPUS_SRC ?= third_party/opus-1.6.1
OPUS_LIB := $(OPUS_SRC)/.libs/libopus.a
OPUS_INC := $(OPUS_SRC)/include

CC      ?= gcc
CFLAGS  := -O2 -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE
LDFLAGS := -static -lm

BIN = build/alith_opus_wav2bin build/alith_opus_bin2wav \
      build/alith_loudness

all: $(BIN)

# build the opus tarball if the static lib is missing
$(OPUS_LIB):
	cd $(OPUS_SRC) && ./configure --disable-shared --enable-static \
		--disable-doc --disable-extra-programs \
		--disable-maintainer-mode CFLAGS="-O2" \
		> /dev/null && $(MAKE) -j$$(nproc) > /dev/null

build/alith_opus_wav2bin: src/wav2bin.c src/pcm_resampler.c \
		src/audio_decode.c src/cli_common.c $(OPUS_LIB) | build
	$(CC) $(CFLAGS) -Isrc -I$(OPUS_INC) -Ithird_party src/wav2bin.c \
		src/pcm_resampler.c src/audio_decode.c src/cli_common.c \
		$(OPUS_LIB) -o $@ $(LDFLAGS)

build/alith_opus_bin2wav: src/bin2wav.c src/wav_writer.c $(OPUS_LIB) | build
	$(CC) $(CFLAGS) -Isrc -I$(OPUS_INC) src/bin2wav.c src/wav_writer.c \
		$(OPUS_LIB) -o $@ $(LDFLAGS)

build/alith_loudness: src/loudness_main.c src/loudness.c \
		src/audio_decode.c src/cli_common.c src/wav_writer.c | build
	$(CC) $(CFLAGS) -Isrc -Ithird_party src/loudness_main.c \
		src/loudness.c src/audio_decode.c src/cli_common.c \
		src/wav_writer.c -o $@ $(LDFLAGS)

build:
	mkdir -p build

clean:
	rm -rf build

# acceptance checks (self-contained); set CORPUS=<dir> to also compare the
# 53 golden .bin files in test/bins against a fresh conversion
CORPUS ?=
check: all
	./scripts/check.sh $(CORPUS)

.PHONY: all clean check
