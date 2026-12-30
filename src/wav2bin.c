/*
 * alith_opus_wav2bin.c — convert any common audio file (WAV/MP3/FLAC/OGG/...) into a
 * Clover MCU prompt-sound .bin (raw concatenated Opus frames).
 *
 * Output contract (must match the MCU prompt player):
 *   - Opus: 16000 Hz, mono, 20 ms frames (320 samples)
 *   - CBR 32000 bps  ->  exactly 80 bytes per frame, concatenated
 *   - VOIP application, complexity 1, VBR/FEC/DTX off
 *   - final partial frame is zero-padded so file size is always N * 80
 *
 * Transport header (AR1 SPI file-sync rule):
 *   bins smaller than --threshold (default 1800) bytes get a 2-byte dummy
 *   payload (default 0xAE 0x86) prepended. The AR1 transport strips this
 *   payload before the file lands in the MCU's /tmp, so the device never
 *   sees it. Use --no-header to disable, --threshold N to change the size
 *   cutoff, --header-hex AABB to change the magic.
 *
 * Array mode (--array): additionally emit a C header file with the *raw*
 * frames as a const byte array (no transport header — compiled-in arrays
 * never pass through the SPI transport).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <math.h>
#include <errno.h>

/* pull in miniaudio as a single translation unit (decoders only) */
#define MA_NO_ENGINE
#define MA_NO_DEVICE_IO
#define MA_NO_GENERATION
#define MA_IMPLEMENTATION

#include "../third_party/miniaudio.h"

#include "opus.h"
#include "pcm_resampler.h"

/* ---- device-fixed encoder parameters (frozen contract) ------------------ */
#define DEV_SAMPLE_RATE 16000
#define DEV_CHANNELS    1
#define DEV_BITRATE     32000
#define DEV_COMPLEXITY  1
#define FRAME_MS        20
#define FRAME_SAMPLES   (DEV_SAMPLE_RATE * FRAME_MS / 1000) /* 320 */
#define FRAME_BYTES     (DEV_BITRATE * FRAME_MS / 8 / 1000) /* 80 */

#define DEFAULT_THRESHOLD 1800
#define DEFAULT_HEADER    {0xAE, 0x86}

/* ---- option block -------------------------------------------------------- */
typedef struct {
	int	 do_header;   /* 0: never prepend */
	long	 threshold;   /* prepend if raw bin size < threshold */
	uint8_t header[2];
	int	 emit_array;  /* also emit .h array file */
} hdr_opts_t;

/* ---- audio decode (any format -> mono float) ------------------------------ */
typedef struct {
	float *  samples;
	size_t   n;
	unsigned rate;
} mono_pcm_t;

static int decode_any(const char *path, mono_pcm_t *out)
{
	ma_decoder_config cfg = ma_decoder_config_init(
		ma_format_f32, 1 /*mono mixdown*/, 0 /*keep native rate*/);
	ma_decoder dec;
	ma_result   r = ma_decoder_init_file(path, &cfg, &dec);
	if (r != MA_SUCCESS) {
		fprintf(stderr, "ERROR: cannot decode %s (ma err %d)\n", path,
			(int)r);
		return -1;
	}

	unsigned rate = 0;
	{
		ma_format fmt;
		ma_uint32 ch;
		ma_decoder_get_data_format(&dec, &fmt, &ch, &rate, NULL, 0);
	}

	size_t cap = 1 << 20; /* grows below */
	size_t len = 0;
	float *buf = malloc(cap * sizeof(float));
	ma_uint64 got = 0;
	for (;;) {
		if (len == cap) {
			cap *= 2;
			buf = realloc(buf, cap * sizeof(float));
		}
		r = ma_decoder_read_pcm_frames(&dec, buf + len,
					       cap - len, &got);
		if (got > 0)
			len += (size_t)got;
		if (got == 0 || (r != MA_SUCCESS && r != MA_AT_END))
			break;
		if (r == MA_AT_END && got == 0)
			break;
	}
	ma_decoder_uninit(&dec);

	if (len == 0) {
		free(buf);
		fprintf(stderr, "ERROR: empty audio %s\n", path);
		return -1;
	}
	out->samples = buf;
	out->n = len;
	out->rate = rate ? rate : 48000;
	return 0;
}

/* ---- encode one mono float PCM buffer to raw bin -------------------------- */
static int encode_bin(const mono_pcm_t *pcm, uint8_t **bin_out,
		      size_t *bin_len)
{
	float *pcm16k = NULL;
	size_t n16 = 0;
	if (pcm->rate != DEV_SAMPLE_RATE) {
		n16 = pcm_resampler_out_len(pcm->n, pcm->rate,
						  DEV_SAMPLE_RATE);
		pcm16k = malloc((n16 + FRAME_SAMPLES) * sizeof(float));
		size_t got = pcm_resampler_run(pcm->samples, pcm->n,
					       pcm->rate, DEV_SAMPLE_RATE,
					       pcm16k, n16);
		if (got != n16) {
			free(pcm16k);
			return -1;
		}
	}
	const float *src = pcm16k ? pcm16k : pcm->samples;
	size_t src_n = pcm16k ? n16 : pcm->n;

	size_t n_frames = (src_n + FRAME_SAMPLES - 1) / FRAME_SAMPLES;
	uint8_t *bin = malloc(n_frames * FRAME_BYTES);
	int16_t  frame[FRAME_SAMPLES];

	int err = 0;
	OpusEncoder *enc =
		opus_encoder_create(DEV_SAMPLE_RATE, DEV_CHANNELS,
				    OPUS_APPLICATION_VOIP, &err);
	if (err != OPUS_OK || !enc) {
		fprintf(stderr, "ERROR: opus_encoder_create failed (%d)\n",
			err);
		free(pcm16k);
		return -1;
	}
	opus_encoder_ctl(enc, OPUS_SET_BITRATE(DEV_BITRATE));
	opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(DEV_COMPLEXITY));
	opus_encoder_ctl(enc, OPUS_SET_VBR(0));
	opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(0));
	opus_encoder_ctl(enc, OPUS_SET_DTX(0));
	opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(0));

	for (size_t f = 0; f < n_frames; f++) {
		/* copy + zero-pad the final partial frame */
		size_t have = src_n - f * FRAME_SAMPLES;
		if (have > FRAME_SAMPLES)
			have = FRAME_SAMPLES;
		for (size_t i = 0; i < have; i++) {
			float v = src[f * FRAME_SAMPLES + i];
			if (v > 1.0f)
				v = 1.0f;
			if (v < -1.0f)
				v = -1.0f;
			frame[i] = (int16_t)lrintf(v * 32767.0f);
		}
		memset(frame + have, 0, sizeof(int16_t) * (FRAME_SAMPLES - have));

		int nb = opus_encode(enc, frame, FRAME_SAMPLES,
				     bin + f * FRAME_BYTES, FRAME_BYTES);
		if (nb < 0) {
			fprintf(stderr, "ERROR: opus_encode frame %zu: %s\n",
				f, opus_strerror(nb));
			opus_encoder_destroy(enc);
			free(pcm16k);
			free(bin);
			return -1;
		}
		if (nb < (int)FRAME_BYTES) {
			/* CBR should always fill 80; zero-pad the tail just
			 * in case (opus padding, ignored by decoder) */
			memset(bin + f * FRAME_BYTES + nb, 0,
			       FRAME_BYTES - (size_t)nb);
		} else if (nb > (int)FRAME_BYTES) {
			fprintf(stderr,
				"ERROR: frame %zu encoded to %d bytes (> %d)"
				" — CBR broken?\n",
				f, nb, FRAME_BYTES);
			opus_encoder_destroy(enc);
			free(pcm16k);
			free(bin);
			return -1;
		}
	}

	opus_encoder_destroy(enc);
	free(pcm16k);
	*bin_out = bin;
	*bin_len = n_frames * FRAME_BYTES;
	return 0;
}

/* ---- output helpers ------------------------------------------------------- */

static int write_all(const char *path, const void *data, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "ERROR: cannot write %s\n", path);
		return -1;
	}
	if (n && fwrite(data, 1, n, f) != n) {
		fclose(f);
		return -1;
	}
	fclose(f);
	return 0;
}

static void sanitize_ident(const char *in, char *out, size_t cap)
{
	size_t j = 0;
	for (size_t i = 0; in[i] && j + 1 < cap; i++) {
		char c = in[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '_') {
			out[j++] = c;
		}
	}
	out[j] = '\0';
}

/* emit <name>.h with  const unsigned char <ident>[]= {...}; <ident>_len;  */
static int write_array_header(const char *path, const char *sym,
			      const uint8_t *raw, size_t n)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;
	fprintf(f, "/* generated by alith_opus_wav2bin — raw Opus prompt frames\n"
		   " * 16000 Hz / mono / 20 ms / CBR 32 kbps, %zu frames\n"
		   " * device contract: see README (do NOT add the AE86 "
		   "transport header)\n */\n"
		   "#ifndef %s_H\n#define %s_H\n\n"
		   "const unsigned char %s[] = {\n",
		n / FRAME_BYTES, sym, sym, sym);
	for (size_t i = 0; i < n; i += 12) {
		fprintf(f, "\t");
		for (size_t j = i; j < n && j < i + 12; j++)
			fprintf(f, "0x%02x, ", raw[j]);
		fprintf(f, "\n");
	}
	fprintf(f, "};\n\nconst unsigned int %s_len = %zu;\n\n"
		   "#endif /* %s_H */\n",
		sym, n, sym);
	fclose(f);
	return 0;
}

static int mkdir_p(const char *path)
{
	char  tmp[1024];
	char *p;
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

/* convert one input file; returns 0 ok */
static int convert_one(const char *in_path, const char *out_dir,
		       const char *rel_name, const hdr_opts_t *ho)
{
	mono_pcm_t pcm;
	if (decode_any(in_path, &pcm) != 0)
		return -1;

	uint8_t *raw = NULL;
	size_t raw_len = 0;
	int rc = encode_bin(&pcm, &raw, &raw_len);
	free(pcm.samples);
	if (rc != 0)
		return -1;

	/* output paths */
	char base[512];
	snprintf(base, sizeof(base), "%s", rel_name);
	char *dot = strrchr(base, '.');
	if (dot)
		*dot = '\0';

	char bin_path[2048], hdr_path[2048];
	snprintf(bin_path, sizeof(bin_path), "%s/%s.bin", out_dir, base);
	snprintf(hdr_path, sizeof(hdr_path), "%s/%s.h", out_dir, base);

	/* the .bin actually shipped: may carry the transport payload */
	int use_hdr = (ho->do_header && (long)raw_len < ho->threshold);
	size_t out_len = raw_len + (use_hdr ? 2 : 0);

	uint8_t *out = malloc(out_len);
	if (use_hdr) {
		out[0] = ho->header[0];
		out[1] = ho->header[1];
		memcpy(out + 2, raw, raw_len);
	} else {
		memcpy(out, raw, raw_len);
	}

	rc = write_all(bin_path, out, out_len);
	if (rc == 0 && ho->emit_array) {
		char sym[256];
		sanitize_ident(base, sym, sizeof(sym));
		rc = write_array_header(hdr_path, sym, raw, raw_len);
	}

	printf("%-34s -> %s  %zu B raw (%zu frames x %d B)"
	       "%s%s\n",
	       rel_name, bin_path + strlen(out_dir) + 1, raw_len,
	       raw_len / FRAME_BYTES, FRAME_BYTES,
	       use_hdr ? "  +AE86 transport payload" : "",
	       ho->emit_array ? "  +array .h" : "");

	free(raw);
	free(out);
	return rc;
}

/* ---- recursive batch ------------------------------------------------------ */

static int is_audio_ext(const char *name)
{
	const char *ext = strrchr(name, '.');
	if (!ext)
		return 0;
	ext++;
	static const char *ok[] = {".wav", ".mp3", ".flac", ".ogg", ".opus",
				   ".aac", ".m4a", ".mp4", ".wv", ".aiff", ".aif", NULL};
	char lower[16];
	snprintf(lower, sizeof(lower), "%s", ext);
	for (char *p = lower; *p; p++)
		*p = (*p >= 'A' && *p <= 'Z') ? *p + 32 : *p;
	for (int i = 0; ok[i]; i++) {
		char e[16];
		snprintf(e, sizeof(e), "%s", ok[i] + 1);
		if (strcmp(lower, e) == 0)
			return 1;
	}
	return 0;
}

static int walk_dir(const char *in_root, const char *out_root,
		    const hdr_opts_t *ho, int *converted, int *failed)
{
	DIR *d = opendir(in_root);
	if (!d) {
		fprintf(stderr, "ERROR: cannot open dir %s\n", in_root);
		return -1;
	}
	struct dirent *ent;
	while ((ent = readdir(d))) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
			continue;
		char in_path[2048], out_path[2048];
		snprintf(in_path, sizeof(in_path), "%s/%s", in_root,
			 ent->d_name);
		struct stat st;
		if (stat(in_path, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			snprintf(out_path, sizeof(out_path), "%s/%s",
				 out_root, ent->d_name);
			mkdir_p(out_path);
			walk_dir(in_path, out_path, ho, converted, failed);
		} else if (is_audio_ext(ent->d_name)) {
			if (convert_one(in_path, out_root, ent->d_name, ho) == 0)
				(*converted)++;
			else
				(*failed)++;
		}
	}
	closedir(d);
	return 0;
}

/* ---- usage / main --------------------------------------------------------- */

static void usage(const char *argv0)
{
	printf(
	    "alith_opus_wav2bin — Clover prompt sound maker (any audio -> MCU Opus .bin)\n\n"
	    "USAGE:\n"
	    "  dir>%s -i <file|dir> -o <out_dir> [options]\n\n"
	    "Device contract (fixed, matches the MCU prompt player):\n"
	    "  16000 Hz / mono / 20 ms frames / CBR 32 kbps / VOIP / cplx 1\n"
	    "  -> raw concatenated Opus frames, exactly %d bytes each.\n\n"
	    "OPTIONS:\n"
	    "  -i <path>    input audio file or directory (recursive)\n"
	    "  -o <dir>     output directory (created if missing)\n"
	    "  --no-header  never add the AR1 transport payload\n"
	    "  --threshold N  add payload only if raw bin < N bytes"
	    " (default %d)\n"
	    "  --header-hex AABB  2-byte payload magic (default AE86)\n"
	    "  --array      also emit a C header (const byte array) for\n"
	    "               compiled-in prompt resources (no transport payload)\n"
	    "  -h           this help\n\n"
	    "AR1 TRANSPORT RULE (why the AE86 payload exists):\n"
	    "  Prompt .bin files are pushed to the persist partition and synced\n"
	    "  to the MCU over SPI by the AR1 file-sync service. Files smaller\n"
	    "  than the threshold are sent with a 2-byte payload header; the\n"
	    "  transport strips it, so the MCU /tmp file is the raw bin. The\n"
	    "  magic value itself is meaningless; it only exists to make the\n"
	    "  pre-transport file match the rule.\n",
	    argv0, FRAME_BYTES, DEFAULT_THRESHOLD);
}

int main(int argc, char **argv)
{
	const char *in_path = NULL, *out_dir = NULL;
	hdr_opts_t ho = {.do_header = 1,
			 .threshold = DEFAULT_THRESHOLD,
			 .header = DEFAULT_HEADER,
			 .emit_array = 0};

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-i") && i + 1 < argc)
			in_path = argv[++i];
		else if (!strcmp(argv[i], "-o") && i + 1 < argc)
			out_dir = argv[++i];
		else if (!strcmp(argv[i], "--no-header"))
			ho.do_header = 0;
		else if (!strcmp(argv[i], "--threshold") && i + 1 < argc)
			ho.threshold = strtol(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--header-hex") && i + 1 < argc) {
			unsigned v = strtoul(argv[++i], NULL, 16);
			ho.header[0] = (uint8_t)(v >> 8);
			ho.header[1] = (uint8_t)v;
		} else if (!strcmp(argv[i], "--array"))
			ho.emit_array = 1;
		else if (!strcmp(argv[i], "-h")) {
			usage(argv[0]);
			return 0;
		} else {
			usage(argv[0]);
			return 1;
		}
	}

	if (!in_path || !out_dir) {
		usage(argv[0]);
		return 1;
	}

	struct stat st;
	if (stat(in_path, &st) == 0 && S_ISREG(st.st_mode)) {
		mkdir_p(out_dir);
		const char *base = strrchr(in_path, '/');
		base = base ? base + 1 : in_path;
		return convert_one(in_path, out_dir, base, &ho);
	}

	int converted = 0, failed = 0;
	mkdir_p(out_dir);
	walk_dir(in_path, out_dir, &ho, &converted, &failed);
	printf("\ndone: %d converted, %d failed\n", converted, failed);
	return failed ? 1 : 0;
}
