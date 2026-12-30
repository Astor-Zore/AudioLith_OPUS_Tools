/*
 * loudness_main.c — alith_opus_loudness
 *
 * Loudness leveling only: no container/format conversion, no opus.  Reads
 * any audio miniaudio can decode, measures it (BS.1770 K-weighting), applies
 * one scalar gain, and writes a PCM16 WAV with the *source* sample rate and
 * channel count.
 */
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "audio_decode.h"
#include "cli_common.h"
#include "loudness.h"
#include "wav_writer.h"

#define DEFAULT_CEILING (-1.0)

enum { MODE_NONE = 0, MODE_GAIN = 1, MODE_KRMS = 2, MODE_LUFS = 3 };

typedef struct {
	int    mode;
	double gain_db;    /* MODE_GAIN */
	double target;     /* MODE_KRMS: dBFS, MODE_LUFS: LUFS */
	double ceiling;    /* dBFS, hard peak cap for every mode */
	int    no_clip;
	int    analyze;
} opts_t;

typedef struct {
	double min, max;   /* landed value of the target metric */
	int    n_metric;
	int    limited;
	int    clipped_files;
} stats_t;

static void usage(const char *a0)
{
	fprintf(stderr,
		"alith_opus_loudness — loudness leveling (no format conversion)\n"
		"\n"
		"USAGE:\n"
		"  %s -i <file|dir> -o <out_dir> <mode> [options]\n"
		"  %s -i <file|dir> --analyze [mode] [options]  (measure only)\n"
		"\n"
		"MODES (pick one):\n"
		"  --gain <x|NdB>          fixed gain: bare number = multiplier,\n"
		"                          NdB = decibels (e.g. 1.5 / +3dB)\n"
		"  --target-krms <dBFS>    K-weighted RMS target (sample-gated at\n"
		"                          %.0f dBFS on the unweighted signal)\n"
		"  --target-lufs <LUFS>    ITU-R BS.1770-4 integrated loudness\n"
		"                          (needs >= 400 ms of audio)\n"
		"\n"
		"OPTIONS:\n"
		"  --peak-ceiling <dBFS>   hard peak cap, default %.0f dBFS\n"
		"  --no-clip               fail (write nothing) if a sample clips\n"
		"  --analyze               measure and report only, write nothing\n"
		"\n"
		"OUTPUT: PCM16 WAV, same sample rate and channel count as the source.\n"
		"One scalar gain is applied to every channel.\n",
		a0, a0, LOUDNESS_SILENCE_GATE_DB, DEFAULT_CEILING);
}

/* ---- one file ------------------------------------------------------------- */

static int process_one(const char *in_path, const char *out_dir,
		       const char *rel_name, const char *label,
		       const opts_t *o, stats_t *st)
{
	pcm_buf_t pcm;

	if (audio_decode(in_path, 0 /*keep source channels*/, &pcm) != 0)
		return -1;

	loudness_stats_t ls;

	loudness_measure(pcm.samples, pcm.n, pcm.channels, pcm.rate, &ls);

	const size_t frames = pcm.n / pcm.channels;
	const size_t n = frames * pcm.channels;

	/* ---- decide the gain ---- */
	double want = 0.0, cap = o->ceiling - ls.peak_db;
	int    have_metric = 0, limited = 0;
	double metric_in = 0.0;

	if (o->mode == MODE_GAIN) {
		want = o->gain_db;
	} else if (o->mode == MODE_KRMS) {
		want = o->target - ls.krms_db;
		metric_in = ls.krms_db;
		have_metric = 1;
	} else if (o->mode == MODE_LUFS) {
		if (!ls.lufs_valid) {
			fprintf(stderr,
				"ERROR: %s: shorter than 400 ms — integrated"
				" LUFS is undefined; use --target-krms\n",
				label);
			audio_decode_free(&pcm);
			return -1;
		}
		want = o->target - ls.lufs;
		metric_in = ls.lufs;
		have_metric = 1;
	}

	double gain_db = want;

	if (want > cap) {
		gain_db = cap;
		limited = 1;
	}

	const double gain = pow(10.0, gain_db / 20.0);

	/* ---- apply, clamp, count clipped samples ---- */
	int16_t *out = malloc((n ? n : 1) * sizeof(int16_t));
	int      clipped = 0;

	if (!out) {
		audio_decode_free(&pcm);
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		float v = pcm.samples[i] * (float)gain;

		if (v > 1.0f) {
			v = 1.0f;
			clipped++;
		} else if (v < -1.0f) {
			v = -1.0f;
			clipped++;
		}
		long q = lrintf(v * 32768.0f);

		if (q > 32767)
			q = 32767;
		if (q < -32768)
			q = -32768;
		out[i] = (int16_t)q;
	}
	audio_decode_free(&pcm);

	/* ---- report ---- */
	char base[512];

	snprintf(base, sizeof(base), "%s", rel_name);
	char *dot = strrchr(base, '.');

	if (dot)
		*dot = '\0';

	char lufs_s[24];

	if (ls.lufs_valid)
		snprintf(lufs_s, sizeof(lufs_s), "%7.2f", ls.lufs);
	else
		snprintf(lufs_s, sizeof(lufs_s), "    n/a");

	printf("%-30s -> %-30s %7zu B %5.2fs %5uHz/%uch  peak %7.2f  krms"
	       " %7.2f  lufs %s  crest %6.2f",
	       label, base, frames * pcm.channels * 2,
	       pcm.rate ? (double)frames / pcm.rate : 0.0, pcm.rate,
	       pcm.channels, ls.peak_db, ls.krms_db, lufs_s, ls.crest_db);
	if (o->mode != MODE_NONE)
		printf("  gain %+6.2f%s  clip %d", gain_db,
		       limited ? "(lim)" : "", clipped);
	printf("%s\n", o->analyze ? "  [analyze]" : "");

	/* ---- stats ---- */
	if (have_metric && !o->analyze) {
		const double landed = metric_in + gain_db;

		if (!st->n_metric) {
			st->min = st->max = landed;
		} else {
			if (landed < st->min)
				st->min = landed;
			if (landed > st->max)
				st->max = landed;
		}
		st->n_metric++;
	}
	if (limited)
		st->limited++;
	if (clipped)
		st->clipped_files++;

	/* ---- clipping policy ---- */
	if (clipped > 0 && !o->analyze) {
		if (o->no_clip) {
			fprintf(stderr,
				"ERROR: %s: %d samples clipped (--no-clip)"
				" — not written\n",
				label, clipped);
			free(out);
			return -1;
		}
		fprintf(stderr, "WARN: %s: %d samples clipped\n", label,
			clipped);
	}
	if (o->analyze) {
		free(out);
		return 0;
	}

	char wav_path[2048];

	snprintf(wav_path, sizeof(wav_path), "%s/%s.wav", out_dir, base);
	int rc = wav_writer_write_ex(wav_path, pcm.rate, pcm.channels, out,
				     frames);

	if (rc != 0)
		fprintf(stderr, "ERROR: cannot write %s\n", wav_path);
	free(out);
	return rc;
}

/* ---- directory walk ------------------------------------------------------- */

static int walk_dir(const char *in_root, const char *out_root,
		    const char *rel_prefix, const opts_t *o, stats_t *st,
		    int *ok, int *failed)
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
			walk_dir(in_path, out_path, sub, o, st, ok, failed);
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

		if (process_one(in_path, out_root, ent->d_name, label, o,
				st) == 0)
			(*ok)++;
		else
			(*failed)++;
	}
	closedir(d);
	return 0;
}

int main(int argc, char **argv)
{
	const char *in_path = NULL, *out_dir = NULL;
	opts_t o = {.mode = MODE_NONE,
		    .gain_db = 0.0,
		    .target = 0.0,
		    .ceiling = DEFAULT_CEILING,
		    .no_clip = 0,
		    .analyze = 0};
	int saw_mode = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-i") && i + 1 < argc) {
			in_path = argv[++i];
		} else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
			out_dir = argv[++i];
		} else if (!strcmp(argv[i], "--gain") && i + 1 < argc) {
			if (parse_gain(argv[++i], &o.gain_db) != 0) {
				fprintf(stderr,
					"ERROR: --gain needs a multiplier"
					" (>0) or a dB value (e.g. 1.5 /"
					" +6dB)\n");
				return 1;
			}
			o.mode = MODE_GAIN;
			saw_mode++;
		} else if (!strcmp(argv[i], "--target-krms") &&
			   i + 1 < argc) {
			if (parse_db(argv[++i], &o.target) != 0) {
				fprintf(stderr,
					"ERROR: --target-krms needs a dBFS"
					" value (e.g. -20.5)\n");
				return 1;
			}
			o.mode = MODE_KRMS;
			saw_mode++;
		} else if (!strcmp(argv[i], "--target-lufs") &&
			   i + 1 < argc) {
			if (parse_db(argv[++i], &o.target) != 0) {
				fprintf(stderr,
					"ERROR: --target-lufs needs a LUFS"
					" value (e.g. -20)\n");
				return 1;
			}
			o.mode = MODE_LUFS;
			saw_mode++;
		} else if (!strcmp(argv[i], "--peak-ceiling") &&
			   i + 1 < argc) {
			if (parse_db(argv[++i], &o.ceiling) != 0) {
				fprintf(stderr,
					"ERROR: --peak-ceiling needs a dBFS"
					" value (e.g. -1)\n");
				return 1;
			}
		} else if (!strcmp(argv[i], "--no-clip")) {
			o.no_clip = 1;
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

	if (saw_mode > 1) {
		fprintf(stderr,
			"ERROR: pick one of --gain / --target-krms /"
			" --target-lufs\n");
		return 1;
	}
	if (!in_path) {
		usage(argv[0]);
		return 1;
	}
	if (!o.analyze && (o.mode == MODE_NONE || !out_dir)) {
		fprintf(stderr,
			"ERROR: need a mode and -o (or use --analyze)\n");
		usage(argv[0]);
		return 1;
	}
	if (!out_dir)
		out_dir = ".";

	stats_t st = {.min = 1e9, .max = -1e9};

	struct stat sb;

	if (stat(in_path, &sb) == 0 && S_ISREG(sb.st_mode)) {
		if (!o.analyze)
			mkdir_p(out_dir);
		const char *base = strrchr(in_path, '/');

		base = base ? base + 1 : in_path;
		return process_one(in_path, out_dir, base, base, &o, &st) == 0
			       ? 0
			       : 1;
	}

	int ok = 0, failed = 0;

	if (!o.analyze)
		mkdir_p(out_dir);
	walk_dir(in_path, out_dir, "", &o, &st, &ok, &failed);

	if (st.n_metric > 0)
		printf("\ndone: %d ok, %d failed | landed %.2f .. %.2f"
		       " (spread %.2f) | ceiling-limited %d | clipped %d\n",
		       ok, failed, st.min, st.max, st.max - st.min,
		       st.limited, st.clipped_files);
	else
		printf("\ndone: %d ok, %d failed | ceiling-limited %d |"
		       " clipped %d\n",
		       ok, failed, st.limited, st.clipped_files);
	return failed ? 1 : 0;
}
