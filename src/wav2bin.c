/*
 * alith_opus_wav2bin.c — convert any common audio file (WAV/MP3/FLAC/OGG/...)
 * into a Clover MCU prompt-sound .bin (raw concatenated Opus frames).
 *
 * This tool only *converts*: no loudness leveling, no gain.  Level the
 * material with alith_opus_loudness first (it writes a WAV), then convert.
 *
 * Output contract (must match the MCU prompt player):
 *   - Opus: 16000 Hz, mono, 20 ms frames (320 samples)
 *   - CBR 32000 bps  ->  exactly 80 bytes per frame, concatenated
 *   - VOIP application, complexity 1, VBR/FEC/DTX off
 *   - final partial frame is zero-padded so file size is always N * 80
 *
 * Transport header (AR1 SPI file-sync rule) — OFF by default:
 *   `--header <hex>` (1..4 bytes, e.g. 0xae86) prepends that payload when
 *   the raw bin is smaller than `--header-threshold` (default 1800, strictly
 *   less). The AR1 transport strips the payload before the file lands in the
 *   MCU's /tmp, so the device never sees it; the byte values are meaningless.
 *   Without `--header` the output is always the plain frame contract
 *   (size % 80 == 0). A warning is printed when a small bin is emitted
 *   without the payload.
 *
 * Array mode (--array): additionally emit a C header file with the *raw*
 * frames as a const byte array (no transport header — compiled-in arrays
 * never pass through the SPI transport).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <math.h>
#include <errno.h>

#include "audio_decode.h"
#include "cli_common.h"
#include "pcm_resampler.h"

#include "opus.h"

/* ---- device-fixed encoder parameters (frozen contract) ------------------ */
#define DEV_SAMPLE_RATE 16000
#define DEV_CHANNELS    1
#define DEV_BITRATE     32000
#define DEV_COMPLEXITY  1
#define FRAME_MS        20
#define FRAME_SAMPLES   (DEV_SAMPLE_RATE * FRAME_MS / 1000) /* 320 */
#define FRAME_BYTES     (DEV_BITRATE * FRAME_MS / 8 / 1000) /* 80 */

#define DEFAULT_THRESHOLD 1800
#define MAX_HEADER_BYTES  4
#define SILENCE_GATE_DB   (-50.0) /* samples below this are ignored for RMS */

/* ---- option blocks ------------------------------------------------------- */
typedef struct {
	int	 do_header;   /* 0 = default: never prepend (--header enables) */
	long	 threshold;   /* prepend if raw bin size < threshold */
	uint8_t header[MAX_HEADER_BYTES];
	int	 header_len;  /* 1..4 */
	int	 emit_array;  /* also emit .h array file */
	int	 analyze;     /* measure + report only, write nothing */
} opts_t;

typedef struct {
	int n_files;
} stats_t;

/* ---- option parsing helpers ---------------------------------------------- */

/* --header: 1..4 hex bytes, optional 0x prefix. returns byte count or -1 */
static int parse_hex_bytes(const char *s, uint8_t *out, int max)
{
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	size_t n = strlen(s);

	if (n < 2 || n % 2 || (int)(n / 2) > max)
		return -1;
	for (size_t i = 0; i < n / 2; i++) {
		char b[3] = {s[2 * i], s[2 * i + 1], 0};
		char *ep = NULL;
		long v = strtol(b, &ep, 16);

		if (!ep || *ep)
			return -1;
		out[i] = (uint8_t)v;
	}
	return (int)(n / 2);
}

/* peak / gated RMS of the 16 kHz mono float PCM (report only) */
static void measure_pcm(const float *x, size_t n, double *peak_out,
			double *rms_out)
{
	const double gate = pow(10.0, SILENCE_GATE_DB / 20.0);
	double peak = 0.0, s2 = 0.0;
	size_t act = 0;

	for (size_t i = 0; i < n; i++) {
		double a = fabs((double)x[i]);

		if (a > peak)
			peak = a;
		if (a >= gate) {
			s2 += (double)x[i] * (double)x[i];
			act++;
		}
	}
	*peak_out = peak;
	*rms_out = act ? sqrt(s2 / (double)act) : 0.0;
}

/* ---- encode one mono float PCM buffer to raw bin -------------------------- */

static int encode_bin(const pcm_buf_t *pcm, uint8_t **bin_out,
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
			double v = (double)src[f * FRAME_SAMPLES + i];

			if (v > 1.0)
				v = 1.0;
			else if (v < -1.0)
				v = -1.0;
			frame[i] = (int16_t)lrintf((float)(v * 32767.0));
		}
		memset(frame + have, 0,
		       sizeof(int16_t) * (FRAME_SAMPLES - have));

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

static void sanitize_ident(const char *in, char *out, size_t cap)
{
	size_t j = 0;

	for (size_t i = 0; in[i] && j + 1 < cap; i++) {
		char c = in[i];

		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '_')
			out[j++] = c;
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
	fprintf(f,
		"/* generated by alith_opus_wav2bin — raw Opus prompt frames\n"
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

/* ---- convert one file ----------------------------------------------------- */

static int convert_one(const char *in_path, const char *out_dir,
		       const char *rel_name, const char *label,
		       const opts_t *o, stats_t *st)
{
	pcm_buf_t pcm;

	if (audio_decode(in_path, 1 /*mono mixdown*/, &pcm) != 0)
		return -1;

	uint8_t *raw = NULL;
	size_t raw_len = 0;

	if (encode_bin(&pcm, &raw, &raw_len) != 0) {
		audio_decode_free(&pcm);
		return -1;
	}

	/* report numbers are taken on the 16 kHz mono signal that was encoded */
	double peak = 0.0, rms = 0.0;

	{
		float *pcm16k = NULL;
		size_t n16 = 0;

		if (pcm.rate != DEV_SAMPLE_RATE) {
			n16 = pcm_resampler_out_len(pcm.n, pcm.rate,
						    DEV_SAMPLE_RATE);
			pcm16k = malloc((n16 + FRAME_SAMPLES) * sizeof(float));
			pcm_resampler_run(pcm.samples, pcm.n, pcm.rate,
					  DEV_SAMPLE_RATE, pcm16k, n16);
			measure_pcm(pcm16k, n16, &peak, &rms);
			free(pcm16k);
		} else {
			measure_pcm(pcm.samples, pcm.n, &peak, &rms);
		}
	}
	audio_decode_free(&pcm);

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
	int use_hdr = (o->do_header && (long)raw_len < o->threshold);
	size_t out_len = raw_len + (use_hdr ? (size_t)o->header_len : 0);

	/* ---- report (always printed, also in --analyze) ---- */
	printf("%-30s -> %-30s %6zu B (%3zu fr)  peak %6.2f  rms %6.2f"
	       "  crest %5.2f%s%s%s\n",
	       label, base, out_len, raw_len / FRAME_BYTES,
	       peak > 0.0 ? 20.0 * log10(peak) : -200.0,
	       rms > 0.0 ? 20.0 * log10(rms) : -200.0,
	       (peak > 0.0 && rms > 0.0) ? 20.0 * log10(peak / rms) : 0.0,
	       use_hdr ? "  +hdr" : "",
	       o->emit_array ? "  +array" : "",
	       o->analyze ? "  [analyze]" : "");

	st->n_files++;

	/* ---- warning ---- */
	if (!use_hdr && (long)raw_len < o->threshold && !o->analyze)
		fprintf(stderr,
			"WARN: %s: raw %zu B < %ld — AR1 file-sync needs the"
			" transport payload; pass --header 0xae86\n",
			label, raw_len, o->threshold);

	if (o->analyze) {
		free(raw);
		return 0;
	}

	uint8_t *out = malloc(out_len);

	if (use_hdr) {
		memcpy(out, o->header, (size_t)o->header_len);
		memcpy(out + o->header_len, raw, raw_len);
	} else {
		memcpy(out, raw, raw_len);
	}

	int rc = write_all(bin_path, out, out_len);

	if (rc == 0 && o->emit_array) {
		char sym[256];

		sanitize_ident(base, sym, sizeof(sym));
		rc = write_array_header(hdr_path, sym, raw, raw_len);
	}

	free(raw);
	free(out);
	return rc;
}

/* ---- recursive batch ------------------------------------------------------ */

static int walk_dir(const char *in_root, const char *out_root,
		    const char *rel_prefix, const opts_t *o, stats_t *st,
		    int *converted, int *failed)
{
	DIR *d = opendir(in_root);

	if (!d) {
		fprintf(stderr, "ERROR: cannot open %s\n", in_root);
		return -1;
	}

	struct dirent *ent;

	while ((ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
			continue;

		char in_path[2048], out_path[2048], sub[2048];

		snprintf(in_path, sizeof(in_path), "%s/%s", in_root,
			 ent->d_name);
		struct stat sb;

		if (stat(in_path, &sb) != 0)
			continue;
		if (S_ISDIR(sb.st_mode)) {
			snprintf(out_path, sizeof(out_path), "%s/%s", out_root,
				 ent->d_name);
			if (!o->analyze)
				mkdir_p(out_path);
			if (rel_prefix && *rel_prefix)
				snprintf(sub, sizeof(sub), "%s/%s", rel_prefix,
					 ent->d_name);
			else
				snprintf(sub, sizeof(sub), "%s", ent->d_name);
			walk_dir(in_path, out_path, sub, o, st, converted,
				 failed);
			continue;
		}
		if (!is_audio_ext(ent->d_name))
			continue;

		char label[1024];

		if (rel_prefix && *rel_prefix)
			snprintf(label, sizeof(label), "%s/%s", rel_prefix,
				 ent->d_name);
		else
			snprintf(label, sizeof(label), "%s", ent->d_name);

		if (convert_one(in_path, out_root, ent->d_name, label, o,
				st) == 0)
			(*converted)++;
		else
			(*failed)++;
	}
	closedir(d);
	return 0;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"alith_opus_wav2bin — prompt sound maker (any audio -> MCU"
		" Opus .bin)\n"
		"\n"
		"USAGE:\n"
		"  %s -i <file|dir> -o <out_dir> [options]\n"
		"  %s -i <file|dir> --analyze [options]   (measure only, writes"
		" nothing)\n"
		"\n"
		"Device contract (fixed, matches the MCU prompt player):\n"
		"  16000 Hz / mono / 20 ms frames / CBR 32 kbps / VOIP / cplx 1\n"
		"  -> raw concatenated Opus frames, exactly %d bytes each.\n"
		"\n"
		"OPTIONS:\n"
		"  -i <path>              input file or directory (recursive)\n"
		"  -o <dir>               output directory (mirrors input tree)\n"
		"  --header <hex>         prepend this transport payload (1..4\n"
		"                         bytes, e.g. 0xae86) to small bins.\n"
		"                         OFF by default.\n"
		"  --header-threshold <N> prepend the payload only when the raw\n"
		"                         bin is smaller than N bytes (default\n"
		"                         %d, strictly less). Requires --header.\n"
		"  --array                also emit <name>.h (const byte array,\n"
		"                         never carries the transport header)\n"
		"  --analyze              measure + report only, write nothing\n"
		"  -h, --help             this text\n"
		"\n"
		"NOTES:\n"
		"  - No loudness leveling here: run alith_opus_loudness first.\n"
		"  - Default output is always the plain frame contract (size %% 80"
		" == 0).\n"
		"  - A warning is printed when a small bin is emitted without the\n"
		"    transport payload.\n",
		argv0, argv0, FRAME_BYTES, DEFAULT_THRESHOLD);
}

int main(int argc, char **argv)
{
	const char *in_path = NULL, *out_dir = NULL;
	opts_t o = {.do_header = 0,
		    .threshold = DEFAULT_THRESHOLD,
		    .header_len = 0,
		    .emit_array = 0,
		    .analyze = 0};
	int saw_thr = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-i") && i + 1 < argc) {
			in_path = argv[++i];
		} else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
			out_dir = argv[++i];
		} else if (!strcmp(argv[i], "--header") && i + 1 < argc) {
			int n = parse_hex_bytes(argv[++i], o.header,
						MAX_HEADER_BYTES);

			if (n < 1) {
				fprintf(stderr,
					"ERROR: --header needs 1..4 hex bytes"
					" (e.g. --header 0xae86)\n");
				return 1;
			}
			o.header_len = n;
			o.do_header = 1;
		} else if (!strcmp(argv[i], "--header-threshold") &&
			   i + 1 < argc) {
			char *ep = NULL;
			long v = strtol(argv[++i], &ep, 10);

			if (!ep || *ep || v <= 0) {
				fprintf(stderr,
					"ERROR: --header-threshold needs a"
					" positive integer\n");
				return 1;
			}
			o.threshold = v;
			saw_thr = 1;
		} else if (!strcmp(argv[i], "--array")) {
			o.emit_array = 1;
		} else if (!strcmp(argv[i], "--analyze")) {
			o.analyze = 1;
		} else if (!strcmp(argv[i], "-h") ||
			   !strcmp(argv[i], "--help")) {
			usage(argv[0]);
			return 0;
		} else {
			usage(argv[0]);
			return 1;
		}
	}

	if (saw_thr && !o.do_header) {
		fprintf(stderr, "ERROR: --header-threshold requires --header\n");
		return 1;
	}
	if (!in_path || (!out_dir && !o.analyze)) {
		usage(argv[0]);
		return 1;
	}
	if (!out_dir)
		out_dir = ".";

	stats_t st = {0};
	struct stat sb;

	if (stat(in_path, &sb) == 0 && S_ISREG(sb.st_mode)) {
		if (!o.analyze)
			mkdir_p(out_dir);
		const char *base = strrchr(in_path, '/');

		base = base ? base + 1 : in_path;
		return convert_one(in_path, out_dir, base, base, &o, &st) == 0
			       ? 0
			       : 1;
	}

	int converted = 0, failed = 0;

	if (!o.analyze)
		mkdir_p(out_dir);
	walk_dir(in_path, out_dir, "", &o, &st, &converted, &failed);
	printf("\ndone: %d ok, %d failed\n", converted, failed);
	return failed ? 1 : 0;
}
