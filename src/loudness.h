/*
 * loudness.h — BS.1770 K-weighting and loudness measurement.
 *
 * Two metrics are provided, both measured on the *same* K-weighted signal:
 *
 *   krms_db : K-weighted RMS, sample-gated at -50 dBFS.  The gate is
 *             evaluated on the *unweighted* signal (is this sample silence?),
 *             the measurement on the weighted one.  Defined for any length.
 *   lufs    : ITU-R BS.1770-4 integrated loudness — 400 ms blocks, 75 %
 *             overlap, absolute gate -70 LUFS, relative gate -10 LU.
 *             Requires at least one 400 ms block; lufs_valid == 0 otherwise.
 */
#ifndef LOUDNESS_H
#define LOUDNESS_H

#include <stddef.h>

#define LOUDNESS_SILENCE_GATE_DB (-50.0)

typedef struct {
	double peak_db;   /* max |x| over all channels, dBFS */
	double krms_db;   /* K-weighted, sample-gated RMS, dBFS */
	double lufs;      /* integrated LUFS (valid only if lufs_valid) */
	double crest_db;  /* peak_db - krms_db */
	int    lufs_valid;
} loudness_stats_t;

/* x: interleaved float samples, n = frames * channels, rate in Hz. */
void loudness_measure(const float *x, size_t n, unsigned channels,
		      unsigned rate, loudness_stats_t *st);

#endif
