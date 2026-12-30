/*
 * alith_opus_bin2wav.c — convert a Clover prompt .bin (raw concatenated Opus frames)
 * back to a WAV, for cross-validation of wav2bin output.
 *
 * Frame contract (mirrors the MCU prompt player exactly):
 *   80-byte frames, 20 ms, 16000 Hz mono, opus_decode(frame_size=320).
 * A file whose size is not a multiple of 80 is rejected, except that a
 * trailing partial frame is tolerated if --loose is given (padded with
 * zeros, like the player would feed it).
 *
 * --strip-2 : remove a leading AR1 transport payload (0xAE 0x86) before
 *             decoding — for inspecting files that still carry it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>

#include "opus.h"
#include "wav_writer.h"

#define DEV_SAMPLE_RATE 16000
#define DEV_CHANNELS    1
#define FRAME_MS        20
#define FRAME_SAMPLES   (DEV_SAMPLE_RATE * FRAME_MS / 1000) /* 320 */
#define FRAME_BYTES     80 /* CBR 32 kbps x 20 ms */

static int read_file(const char *path, uint8_t **buf, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "ERROR: cannot open %s\n", path);
		return -1;
	}
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0) {
		fclose(f);
		return -1;
	}
	*buf = malloc(sz);
	if (fread(*buf, 1, sz, f) != (size_t)sz) {
		free(*buf);
		fclose(f);
		return -1;
	}
	fclose(f);
	*n = (size_t)sz;
	return 0;
}

int main(int argc, char **argv)
{
	const char *in_path = NULL, *out_path = NULL;
	int strip2 = 0, loose = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-i") && i + 1 < argc)
			in_path = argv[++i];
		else if (!strcmp(argv[i], "-o") && i + 1 < argc)
			out_path = argv[++i];
		else if (!strcmp(argv[i], "--strip-2"))
			strip2 = 1;
		else if (!strcmp(argv[i], "--loose"))
			loose = 1;
		else {
			fprintf(stderr,
				"Usage: %s -i <prompt.bin> -o <out.wav>"
				" [--strip-2] [--loose]\n"
				"  --strip-2  skip a leading 2-byte transport"
				" payload (AE86)\n"
				"  --loose    tolerate a trailing partial"
				" frame (zero padded)\n",
				argv[0]);
			return 1;
		}
	}
	if (!in_path || !out_path) {
		fprintf(stderr, "Usage: %s -i <prompt.bin> -o <out.wav> [...]\n",
			argv[0]);
		return 1;
	}

	uint8_t *data = NULL;
	size_t n = 0;
	if (read_file(in_path, &data, &n) != 0)
		return 1;

	if (strip2) {
		if (n < 2) {
			fprintf(stderr, "ERROR: too small to strip\n");
			return 1;
		}
		printf("stripping transport payload: %02x %02x\n", data[0],
		       data[1]);
		memmove(data, data + 2, n - 2);
		n -= 2;
	}

	if (n % FRAME_BYTES != 0 && !loose) {
		fprintf(stderr,
			"ERROR: file size %zu is not a multiple of %d —"
			" either not a raw prompt bin or it still carries"
			" the transport payload (try --strip-2, or --loose"
			" for a torn tail)\n",
			n, FRAME_BYTES);
		return 1;
	}

	size_t n_frames = (n + FRAME_BYTES - 1) / FRAME_BYTES;
	int err = 0;
	OpusDecoder *dec =
		opus_decoder_create(DEV_SAMPLE_RATE, DEV_CHANNELS, &err);
	if (err != OPUS_OK) {
		fprintf(stderr, "ERROR: opus_decoder_create (%d)\n", err);
		return 1;
	}

	int16_t *pcm = malloc(n_frames * FRAME_SAMPLES * sizeof(int16_t));
	uint8_t frame[FRAME_BYTES];
	int16_t out_frame[FRAME_SAMPLES];

	size_t total = 0;
	for (size_t f = 0; f < n_frames; f++) {
		size_t have = n - f * FRAME_BYTES;
		if (have > FRAME_BYTES)
			have = FRAME_BYTES;
		memcpy(frame, data + f * FRAME_BYTES, have);
		memset(frame + have, 0, FRAME_BYTES - have);

		int ns = opus_decode(dec, frame, FRAME_BYTES, out_frame,
				     FRAME_SAMPLES, 0);
		if (ns < 0) {
			fprintf(stderr,
				"ERROR: frame %zu decode failed: %s\n", f,
				opus_strerror(ns));
			return 1;
		}
		memcpy(pcm + total, out_frame, ns * sizeof(int16_t));
		total += ns;
	}

	if (wav_writer_write(out_path, DEV_SAMPLE_RATE, pcm, total) != 0) {
		fprintf(stderr, "ERROR: write %s failed\n", out_path);
		return 1;
	}

	printf("%s: %zu frames (%zu B) -> %s: %zu samples (%.2f s @ %u Hz)\n",
	       in_path, n_frames, n, out_path, total,
	       (double)total / DEV_SAMPLE_RATE, DEV_SAMPLE_RATE);
	free(pcm);
	free(data);
	opus_decoder_destroy(dec);
	return 0;
}
