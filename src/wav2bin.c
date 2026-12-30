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
 * Transport header (AR1 SPI file-sync rule) — OFF by default:
 *   `--header <hex>` (1..4 bytes, e.g. 0xae86) prepends that payload when
 *   the raw bin is smaller than `--header-threshold` (default 1800, strictly
 *   less). The AR1 transport strips the payload before the file lands in the
 *   MCU's /tmp, so the device never sees it; the byte values are meaningless.
 *   Without `--header` the output is always the plain frame contract
 *   (size % 80 == 0). A warning is printed when a small bin is emitted
 *   without the payload.
 *
 * Amplitude (applied to the float PCM after resampling, before the single
 * int16 quantisation — Opus bitstreams have no gain field, so it can only be
 * done here):
 *   `--gain <x|NdB>`      fixed gain (bare number = multiplier)
 *   `--target-rms <dBFS>` per-file gain so the silence-gated RMS hits target
 *   `--peak-ceiling <dBFS>` hard peak ceiling for every gain mode (default -1)
 *   `--no-clip`           fail instead of warn when samples clip
 *   `--analyze`           measure + report only, write nothing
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
#include "wav_writer.h"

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
#define DEFAULT_CEILING   (-1.0) /* dBFS, peak ceiling for gain modes */
#define MAX_HEADER_BYTES  4
#define SILENCE_GATE_DB   (-50.0) /* samples below this are ignored for RMS */

/* ---- option blocks ------------------------------------------------------- */
typedef struct {
	int	 do_header;   /* 0 = default: never prepend (--header enables) */
	long	 threshold;   /* prepend if raw bin size < threshold */
	uint8_t header[MAX_HEADER_BYTES];
	int	 header_len;  /* 1..4 */
	int	 emit_array;  /* also emit .h array file */
} hdr_opts_t;

enum { AMP_NONE = 0, AMP_GAIN = 1, AMP_TARGET_RMS = 2 };

typedef struct {
	int	 mode;        /* AMP_NONE / AMP_GAIN / AMP_TARGET_RMS */
	double	 gain_db;     /* AMP_GAIN: fixed gain */
	double	 target_rms;  /* AMP_TARGET_RMS: target RMS in dBFS */
	double	 ceiling;     /* peak ceiling in dBFS (hard cap, all gain modes) */
	int	 no_clip;     /* fail instead of warn on clipping */
	int	 analyze;     /* measure + report only, write nothing */
	int	 wav_out;     /* gain-only mode: write a WAV in the source
				* format (rate/channels) instead of an opus bin */
} amp_opts_t;

typedef struct {
	double	 peak_db, rms_db, crest_db;
	double	 gain_db;
	int	 clipped;     /* samples clamped at +-1.0 */
	int	 limited;     /* gain was capped by the ceiling */
} amp_stats_t;

typedef struct {
	int	 converted, failed, limited, clipped_files, n_rms;
	double	 rms_min, rms_max;
} run_stats_t;

/* ---- audio decode (any format -> float) ---------------------------------- */
typedef struct {
	float *  samples;
	size_t   n;      /* total samples (interleaved if channels > 1) */
	unsigned rate;
	unsigned channels;
} mono_pcm_t;

static int decode_any(const char *path, int mono_mixdown, mono_pcm_t *out)
{
	ma_decoder_config cfg = ma_decoder_config_init(
		ma_format_f32, mono_mixdown ? 1 : 0 /*0=keep source chans*/,
		0 /*keep native rate*/);
	ma_decoder dec;
	ma_result   r = ma_decoder_init_file(path, &cfg, &dec);
	if (r != MA_SUCCESS) {
		fprintf(stderr, "ERROR: cannot decode %s (ma err %d)\n", path,
			(int)r);
		return -1;
	}

	unsigned rate = 0, chans = 1;
	{
		ma_format fmt;
		ma_uint32 ch;
		ma_decoder_get_data_format(&dec, &fmt, &ch, &rate, NULL, 0);
		if (ch > 0)
			chans = ch;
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
	out->channels = chans;
	return 0;
}

/* ---- option parsing helpers ---------------------------------------------- */

/* parse a dBFS value: "-20" / "-20dB" / "-20dBFS" all accepted */
static int parse_db(const char *s, double *out)
{
	char buf[64];
	size_t n = strlen(s);
	const char *end = s + n;

	if (n >= 4 && !strcasecmp(end - 4, "dbfs"))
		end -= 4;
	else if (n >= 2 && !strcasecmp(end - 2, "db"))
		end -= 2;

	size_t k = (size_t)(end - s);
	if (k == 0 || k >= sizeof(buf))
		return -1;
	memcpy(buf, s, k);
	buf[k] = '\0';

	char *ep = NULL;
	double v = strtod(buf, &ep);
	if (!ep || *ep)
		return -1;
	*out = v;
	return 0;
}

/* --gain: bare number = linear multiplier (>0), "dB" suffix = decibels */
static int parse_gain(const char *s, double *gain_db)
{
	size_t n = strlen(s);
	if ((n >= 4 && !strcasecmp(s + n - 4, "dbfs")) ||
	    (n >= 2 && !strcasecmp(s + n - 2, "db"))) {
		double v;
		if (parse_db(s, &v) != 0)
			return -1;
		*gain_db = v;
		return 0;
	}

	char *ep = NULL;
	double m = strtod(s, &ep);
	if (!ep || *ep || !(m > 0.0))
		return -1;
	*gain_db = 20.0 * log10(m);
	return 0;
}

/* --header: 1..4 hex bytes, optional 0x prefix. returns byte count or -1 */
static int parse_hex_bytes(const char *s, uint8_t *out, int max)
{
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	size_t n = strlen(s);
	if (n == 0 || n % 2 != 0 || (int)(n / 2) > max)
		return -1;
	for (size_t i = 0; i < n; i += 2) {
		char h[3] = {s[i], s[i + 1], '\0'};
		char *ep = NULL;
		long v = strtol(h, &ep, 16);
		if (!ep || *ep)
			return -1;
		out[i / 2] = (uint8_t)v;
	}
	return (int)(n / 2);
}

/* ---- amplitude measurement / gain decision -------------------------------- */

/* peak over the whole buffer; RMS over non-silent samples only
 * (|x| < -50 dBFS excluded, so leading/trailing silence does not drag the
 * RMS down and cause an over-boost) */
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

/* gain in dB for this file; the ceiling is a hard cap for every gain mode
 * (AMP_NONE returns 0 without touching anything, so the default output is
 * unchanged). *limited is set when the ceiling won. */
static double compute_gain(const amp_opts_t *ao, double peak, double rms,
			   int *limited)
{
	*limited = 0;
	if (ao->mode == AMP_NONE)
		return 0.0;

	double g_db;
	if (ao->mode == AMP_GAIN) {
		g_db = ao->gain_db;
	} else {
		double rms_db = rms > 0.0 ? 20.0 * log10(rms) : -200.0;
		g_db = ao->target_rms - rms_db;
	}

	double peak_db = peak > 0.0 ? 20.0 * log10(peak) : -200.0;
	double cap = ao->ceiling - peak_db;
	if (g_db > cap) {
		g_db = cap;
		*limited = 1;
	}
	return g_db;
}

/* ---- shared measurement / gain / quantisation helpers --------------------- */

/* measure the float PCM and fill in the stats (peak/rms/crest + the gain
 * decision).  Shared by the opus path (called on the 16 kHz resampled PCM)
 * and the gain-only path (called on the native-rate PCM). */
static void measure_and_decide(const float *src, size_t n,
			       const amp_opts_t *ao, amp_stats_t *st)
{
	double peak = 0.0, rms = 0.0;
	measure_pcm(src, n, &peak, &rms);
	int limited = 0;
	double gain_db = compute_gain(ao, peak, rms, &limited);

	st->peak_db = peak > 0.0 ? 20.0 * log10(peak) : -200.0;
	st->rms_db = rms > 0.0 ? 20.0 * log10(rms) : -200.0;
	st->crest_db = st->peak_db - st->rms_db;
	st->gain_db = gain_db;
	st->limited = limited;
	st->clipped = 0;
}

/* apply the gain, clamp to +-1.0 and quantise (the single int16 rounding) */
static int16_t quant_gain(float s, float gain, int *clipped)
{
	float v = s * gain;
	if (v > 1.0f) {
		v = 1.0f;
		(*clipped)++;
	} else if (v < -1.0f) {
		v = -1.0f;
		(*clipped)++;
	}
	return (int16_t)lrintf(v * 32767.0f);
}

/* quantise for the gain-only WAV path: scale by 32768 (miniaudio decodes
 * s16 as v/32768), so an s16 source round-trips exactly when gain == 1.
 * The opus path keeps *32767 — that convention produced the reference
 * bins and must not change. */
static int16_t quant_gain_wav(float s, float gain, int *clipped)
{
	float v = s * gain;
	if (v > 1.0f) {
		v = 1.0f;
		(*clipped)++;
	} else if (v < -1.0f) {
		v = -1.0f;
		(*clipped)++;
	}
	long q = lrintf(v * 32768.0f);
	if (q > 32767)
		q = 32767;
	if (q < -32768)
		q = -32768;
	return (int16_t)q;
}

/* aggregate one file's result into the batch summary */
static void agg_stats(run_stats_t *rs, const amp_stats_t *st)
{
	if (!rs)
		return;
	/* aggregate the *output* rms (after gain) so the summary tells you
	 * whether the batch actually landed on the target */
	double out_rms = st->rms_db + st->gain_db;
	if (out_rms < rs->rms_min)
		rs->rms_min = out_rms;
	if (out_rms > rs->rms_max)
		rs->rms_max = out_rms;
	rs->n_rms++;
	if (st->limited)
		rs->limited++;
	if (st->clipped)
		rs->clipped_files++;
}

/* clipping policy, shared by both output paths: 0 = carry on, -1 = reject
 * the file (--no-clip) */
static int clip_check(const char *label, const amp_stats_t *st,
		      const amp_opts_t *ao)
{
	if (st->clipped > 0 && !ao->analyze) {
		if (ao->no_clip) {
			fprintf(stderr,
				"ERROR: %s: %d samples clipped (--no-clip) — not written\n",
				label, st->clipped);
			return -1;
		}
		fprintf(stderr, "WARN: %s: %d samples clipped\n", label,
			st->clipped);
	}
	return 0;
}

/* ---- encode one mono float PCM buffer to raw bin -------------------------- */
static int encode_bin(const mono_pcm_t *pcm, const amp_opts_t *ao,
		      uint8_t **bin_out, size_t *bin_len, amp_stats_t *st)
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

	/* ---- measure + decide the gain on the 16 kHz float PCM ----
	 * (must be after resampling: Gibbs overshoot can raise the peak
	 * above the input's, and mono mixdown can lift the level) */
	measure_and_decide(src, src_n, ao, st);
	float gain = (float)pow(10.0, st->gain_db / 20.0);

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
			/* gain applied here, before the single int16 quantisation */
			frame[i] = quant_gain(src[f * FRAME_SAMPLES + i], gain,
					      &st->clipped);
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
/* gain-only mode (--wav): keep the source sample rate and channel count,
 * apply the gain and write a PCM16 WAV.  No resampling, no opus, no
 * transport header. */
static int convert_gain_wav(const char *in_path, const char *out_dir,
			    const char *rel_name, const char *label,
			    const amp_opts_t *ao, run_stats_t *rs)
{
	mono_pcm_t pcm;
	if (decode_any(in_path, 0 /*keep source channels*/, &pcm) != 0)
		return -1;

	amp_stats_t st;
	memset(&st, 0, sizeof(st));
	measure_and_decide(pcm.samples, pcm.n, ao, &st);
	float gain = (float)pow(10.0, st.gain_db / 20.0);

	size_t n_frames = pcm.n / pcm.channels;
	int16_t *out = malloc((pcm.n ? pcm.n : 1) * sizeof(int16_t));
	if (!out) {
		free(pcm.samples);
		return -1;
	}
	for (size_t i = 0; i < n_frames * pcm.channels; i++)
		out[i] = quant_gain_wav(pcm.samples[i], gain, &st.clipped);
	free(pcm.samples);

	char base[512];
	snprintf(base, sizeof(base), "%s", rel_name);
	char *dot = strrchr(base, '.');
	if (dot)
		*dot = '\0';

	char wav_path[2048];
	snprintf(wav_path, sizeof(wav_path), "%s/%s.wav", out_dir, base);

	printf("%-30s -> %-30s %7zu B %5.2fs %5uHz/%uch  peak %6.2f -> %6.2f"
	       "  rms %6.2f -> %6.2f  crest %5.2f  gain %+6.2f%s  clip %d%s\n",
	       label, base, n_frames * pcm.channels * 2,
	       pcm.rate ? (double)n_frames / pcm.rate : 0.0, pcm.rate,
	       pcm.channels, st.peak_db, st.peak_db + st.gain_db, st.rms_db,
	       st.rms_db + st.gain_db, st.crest_db, st.gain_db,
	       st.limited ? "(lim)" : "", st.clipped,
	       ao->analyze ? "  [analyze]" : "");

	agg_stats(rs, &st);
	if (clip_check(label, &st, ao) != 0) {
		free(out);
		return -1;
	}
	if (ao->analyze) {
		free(out);
		return 0;
	}

	int rc = wav_writer_write_ex(wav_path, pcm.rate, pcm.channels, out,
				     n_frames);
	if (rc != 0)
		fprintf(stderr, "ERROR: cannot write %s\n", wav_path);
	free(out);
	return rc;
}

/* convert one input file; returns 0 ok */
static int convert_one(const char *in_path, const char *out_dir,
		       const char *rel_name, const char *label,
		       const hdr_opts_t *ho,
		       const amp_opts_t *ao, run_stats_t *rs)
{
	if (ao->wav_out)
		return convert_gain_wav(in_path, out_dir, rel_name, label, ao,
					rs);

	mono_pcm_t pcm;
	if (decode_any(in_path, 1 /*mono mixdown*/, &pcm) != 0)
		return -1;

	uint8_t *raw = NULL;
	size_t raw_len = 0;
	amp_stats_t st;
	memset(&st, 0, sizeof(st));
	int rc = encode_bin(&pcm, ao, &raw, &raw_len, &st);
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
	size_t out_len = raw_len + (use_hdr ? (size_t)ho->header_len : 0);

	/* ---- report (always printed, also in --analyze) ---- */
	printf("%-30s -> %-30s %6zu B (%3zu fr)  peak %6.2f -> %6.2f  rms"
	       " %6.2f -> %6.2f  crest %5.2f  gain %+6.2f%s  clip %d%s%s%s\n",
	       label, base, out_len, raw_len / FRAME_BYTES,
	       st.peak_db, st.peak_db + st.gain_db,
	       st.rms_db, st.rms_db + st.gain_db, st.crest_db,
	       st.gain_db, st.limited ? "(lim)" : "", st.clipped,
	       use_hdr ? "  +hdr" : "",
	       ho->emit_array ? "  +array" : "",
	       ao->analyze ? "  [analyze]" : "");

	agg_stats(rs, &st);

	/* ---- warnings ---- */
	if (clip_check(label, &st, ao) != 0) {
		free(raw);
		return -1;
	}
	if (!use_hdr && (long)raw_len < ho->threshold && !ao->analyze)
		fprintf(stderr,
			"WARN: %s: raw %zu B < %ld — AR1 file-sync needs the"
			" transport payload; pass --header 0xae86\n",
			label, raw_len, ho->threshold);

	if (ao->analyze) {
		free(raw);
		return 0;
	}

	uint8_t *out = malloc(out_len);
	if (use_hdr) {
		memcpy(out, ho->header, (size_t)ho->header_len);
		memcpy(out + ho->header_len, raw, raw_len);
	} else {
		memcpy(out, raw, raw_len);
	}

	rc = write_all(bin_path, out, out_len);
	if (rc == 0 && ho->emit_array) {
		char sym[256];
		sanitize_ident(base, sym, sizeof(sym));
		rc = write_array_header(hdr_path, sym, raw, raw_len);
	}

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
		    const char *rel_prefix,
		    const hdr_opts_t *ho, const amp_opts_t *ao,
		    run_stats_t *rs, int *converted, int *failed)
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
			if (!ao->analyze)
				mkdir_p(out_path);
			char sub[2048];
			if (rel_prefix && *rel_prefix)
				snprintf(sub, sizeof(sub), "%s/%s",
					 rel_prefix, ent->d_name);
			else
				snprintf(sub, sizeof(sub), "%s", ent->d_name);
			walk_dir(in_path, out_path, sub, ho, ao, rs,
				 converted, failed);
		} else if (is_audio_ext(ent->d_name)) {
			/* keep the subdirectory in the label: several voices
			 * share the same file names */
			char rel[2048];
			if (rel_prefix && *rel_prefix)
				snprintf(rel, sizeof(rel), "%s/%s", rel_prefix,
					 ent->d_name);
			else
				snprintf(rel, sizeof(rel), "%s", ent->d_name);
			if (convert_one(in_path, out_root, ent->d_name, rel, ho,
					ao, rs) == 0)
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
	    "alith_opus_wav2bin — prompt sound maker (any audio -> MCU Opus .bin)\n\n"
	    "USAGE:\n"
	    "  %s -i <file|dir> -o <out_dir> [options]\n"
	    "  %s -i <file|dir> --analyze [options]   (measure only, writes nothing)\n"
	    "  %s -i <file|dir> -o <out_dir> --wav [options]  (gain only, keep format)\n\n"
	    "Device contract (fixed, matches the MCU prompt player):\n"
	    "  16000 Hz / mono / 20 ms frames / CBR 32 kbps / VOIP / cplx 1\n"
	    "  -> raw concatenated Opus frames, exactly %d bytes each.\n\n"
	    "OPTIONS:\n"
	    "  -i <path>        input audio file or directory (recursive)\n"
	    "  -o <dir>         output directory (created if missing)\n"
	    "  --array          also emit a C header (const byte array) for\n"
	    "                   compiled-in prompt resources (never carries the\n"
	    "                   transport header)\n"
	    "  --analyze        measure and report only; nothing is encoded or\n"
	    "                   written (-o may be omitted)\n"
	    "  -h, --help       this help\n\n"
	    "AR1 TRANSPORT HEADER (off by default — output is always the plain\n"
	    "frame contract, i.e. size %% 80 == 0):\n"
	    "  --header <hex>         prepend this payload (1..4 bytes, e.g.\n"
	    "                         0xae86) when the raw bin is smaller than the\n"
	    "                         threshold\n"
	    "  --header-threshold N   size cutoff in bytes, default %d, strictly\n"
	    "                         less (requires --header)\n\n"
	    "AMPLITUDE (applied to the float PCM after resampling and before the\n"
	    "single int16 quantisation):\n"
	    "  --gain <x|NdB>         fixed gain: bare number = multiplier,\n"
	    "                         \"dB\" suffix = decibels (e.g. 1.5 / +6dB)\n"
	    "  --target-rms <dBFS>    per-file gain so the silence-gated RMS lands\n"
	    "                         on this target (mutually exclusive with\n"
	    "                         --gain); \"dB\"/\"dBFS\" suffix accepted\n"
	    "  --peak-ceiling <dBFS>  hard peak ceiling for every gain mode,\n"
	    "                         default %.1f dBFS (only applied when a gain\n"
	    "                         mode is requested)\n"
	    "  --no-clip              fail (and write nothing) if any sample clips\n"
	    "  --wav                  gain-only mode: write a PCM16 WAV with the\n"
	    "                         source sample rate and channel count instead\n"
	    "                         of an opus bin (no resample, no encode;\n"
	    "                         cannot be combined with --header / --array)\n\n"
	    "AR1 TRANSPORT RULE (why the payload exists):\n"
	    "  Prompt .bin files are pushed to the persist partition and synced to\n"
	    "  the MCU over SPI by the AR1 file-sync service. Files smaller than\n"
	    "  the threshold are sent with a payload header which the transport\n"
	    "  strips, so the MCU /tmp file is the raw bin. The byte values are\n"
	    "  meaningless. Without --header the tool prints a warning for small\n"
	    "  bins so the requirement is not forgotten.\n",
	    argv0, argv0, argv0, FRAME_BYTES, DEFAULT_THRESHOLD,
	    DEFAULT_CEILING);
}

int main(int argc, char **argv)
{
	const char *in_path = NULL, *out_dir = NULL;
	hdr_opts_t ho = {.do_header = 0,
			 .threshold = DEFAULT_THRESHOLD,
			 .header = {0},
			 .header_len = 0,
			 .emit_array = 0};
	amp_opts_t ao = {.mode = AMP_NONE,
			 .gain_db = 0.0,
			 .target_rms = 0.0,
			 .ceiling = DEFAULT_CEILING,
			 .no_clip = 0,
			 .analyze = 0,
			 .wav_out = 0};
	int saw_gain = 0, saw_target = 0, saw_thr = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-i") && i + 1 < argc)
			in_path = argv[++i];
		else if (!strcmp(argv[i], "-o") && i + 1 < argc)
			out_dir = argv[++i];
		else if (!strcmp(argv[i], "--array"))
			ho.emit_array = 1;
		else if (!strcmp(argv[i], "--analyze"))
			ao.analyze = 1;
		else if (!strcmp(argv[i], "--no-clip"))
			ao.no_clip = 1;
		else if (!strcmp(argv[i], "--header") && i + 1 < argc) {
			int n = parse_hex_bytes(argv[++i], ho.header,
						MAX_HEADER_BYTES);
			if (n < 1) {
				fprintf(stderr,
					"ERROR: --header needs 1..4 hex bytes"
					" (e.g. --header 0xae86)\n");
				return 1;
			}
			ho.header_len = n;
			ho.do_header = 1;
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
			ho.threshold = v;
			saw_thr = 1;
		} else if (!strcmp(argv[i], "--gain") && i + 1 < argc) {
			if (parse_gain(argv[++i], &ao.gain_db) != 0) {
				fprintf(stderr,
					"ERROR: --gain needs a multiplier (>0)"
					" or a dB value (e.g. 1.5 / +6dB)\n");
				return 1;
			}
			ao.mode = AMP_GAIN;
			saw_gain = 1;
		} else if (!strcmp(argv[i], "--target-rms") &&
			   i + 1 < argc) {
			if (parse_db(argv[++i], &ao.target_rms) != 0) {
				fprintf(stderr,
					"ERROR: --target-rms needs a dBFS"
					" value (e.g. -20)\n");
				return 1;
			}
			ao.mode = AMP_TARGET_RMS;
			saw_target = 1;
		} else if (!strcmp(argv[i], "--peak-ceiling") &&
			   i + 1 < argc) {
			if (parse_db(argv[++i], &ao.ceiling) != 0) {
				fprintf(stderr,
					"ERROR: --peak-ceiling needs a dBFS"
					" value (e.g. -1)\n");
				return 1;
			}
		} else if (!strcmp(argv[i], "--wav")) {
			ao.wav_out = 1;
		} else if (!strcmp(argv[i], "-h") ||
			   !strcmp(argv[i], "--help")) {
			usage(argv[0]);
			return 0;
		} else {
			usage(argv[0]);
			return 1;
		}
	}

	if (saw_gain && saw_target) {
		fprintf(stderr,
			"ERROR: --gain and --target-rms are mutually exclusive\n");
		return 1;
	}
	if (saw_thr && !ho.do_header) {
		fprintf(stderr, "ERROR: --header-threshold requires --header\n");
		return 1;
	}
	if (ao.wav_out && (ho.do_header || ho.emit_array)) {
		fprintf(stderr,
			"ERROR: --wav (gain-only) cannot be combined with"
			" --header / --array\n");
		return 1;
	}
	if (!in_path || (!out_dir && !ao.analyze)) {
		usage(argv[0]);
		return 1;
	}
	if (!out_dir)
		out_dir = ".";

	run_stats_t rs = {.rms_min = 1e9, .rms_max = -1e9};

	struct stat st;
	if (stat(in_path, &st) == 0 && S_ISREG(st.st_mode)) {
		if (!ao.analyze)
			mkdir_p(out_dir);
		const char *base = strrchr(in_path, '/');
		base = base ? base + 1 : in_path;
		return convert_one(in_path, out_dir, base, base, &ho, &ao, &rs) ==
				       0
			       ? 0
			       : 1;
	}

	int converted = 0, failed = 0;
	if (!ao.analyze)
		mkdir_p(out_dir);
	walk_dir(in_path, out_dir, "", &ho, &ao, &rs, &converted, &failed);
	if (rs.n_rms > 0)
		printf("\ndone: %d ok, %d failed | rms %.2f .. %.2f dBFS"
		       " (spread %.2f) | ceiling-limited %d | clipped %d\n",
		       converted, failed, rs.rms_min, rs.rms_max,
		       rs.rms_max - rs.rms_min, rs.limited, rs.clipped_files);
	else
		printf("\ndone: %d ok, %d failed\n", converted, failed);
	return failed ? 1 : 0;
}
