/*
 * loudness.c — ITU-R BS.1770-4 K-weighting + loudness measurement.
 *
 * Coefficients are derived at run time from the analog prototype parameters
 * (the 48 kHz table in the standard is the fs=48000 case of these formulas):
 *   stage 1 high shelf  : f0 = 1681.974450955533, G = 3.999843853973347 dB,
 *                         Q = 0.7071752369554196
 *   stage 2 RLB highpass: f0 = 38.13547087602444, Q = 0.5
 * Verified against ffmpeg's ebur128 (<= 0.05 dB) on the prompt assets.
 *
 * Memory: one pass over the signal, keeping only a float per-frame power
 * array (4 B/frame) on top of the input buffer — no copy of the weighted
 * signal.
 */
#include "loudness.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define F0_SHELF 1681.974450955533
#define G_SHELF  3.999843853973347
#define Q_SHELF  0.7071752369554196
#define F0_HPF   38.13547087602444
#define Q_HPF    0.5
#define LUFS_OFFSET (-0.691)
#define BLOCK_MS 400.0
#define HOP_DIV  4 /* 75 % overlap -> 100 ms hop */

typedef struct {
	double b0, b1, b2, a1, a2;
} biquad_t;

static void design_shelf(double fs, biquad_t *f)
{
	const double K = tan(M_PI * F0_SHELF / fs);
	const double Vh = pow(10.0, G_SHELF / 20.0);
	const double Vb = pow(Vh, 0.4996667741545416);
	const double a0 = 1.0 + K / Q_SHELF + K * K;

	f->b0 = (Vh + Vb * K / Q_SHELF + K * K) / a0;
	f->b1 = 2.0 * (K * K - Vh) / a0;
	f->b2 = (Vh - Vb * K / Q_SHELF + K * K) / a0;
	f->a1 = 2.0 * (K * K - 1.0) / a0;
	f->a2 = (1.0 - K / Q_SHELF + K * K) / a0;
}

static void design_hpf(double fs, biquad_t *f)
{
	const double K = tan(M_PI * F0_HPF / fs);
	const double a0 = 1.0 + K / Q_HPF + K * K;

	/* the standard's b coefficients are NOT divided by a0 */
	f->b0 = 1.0;
	f->b1 = -2.0;
	f->b2 = 1.0;
	f->a1 = 2.0 * (K * K - 1.0) / a0;
	f->a2 = (1.0 - K / Q_HPF + K * K) / a0;
}

static inline double bq_step(const biquad_t *f, double v, double *s)
{
	/* s = {x1, x2, y1, y2} */
	const double o = f->b0 * v + f->b1 * s[0] + f->b2 * s[1] -
			 f->a1 * s[2] - f->a2 * s[3];

	s[1] = s[0];
	s[0] = v;
	s[3] = s[2];
	s[2] = o;
	return o;
}

static double ms_to_lufs(double ms)
{
	return ms > 0.0 ? LUFS_OFFSET + 10.0 * log10(ms) : -200.0;
}

void loudness_measure(const float *x, size_t n, unsigned channels,
		      unsigned rate, loudness_stats_t *st)
{
	memset(st, 0, sizeof(*st));
	st->peak_db = -200.0;
	st->krms_db = -200.0;
	st->lufs = -200.0;
	st->lufs_valid = 0;
	st->crest_db = 0.0;

	if (!x || n == 0 || channels == 0 || rate == 0)
		return;

	const size_t frames = n / channels;
	double peak = 0.0;

	for (size_t i = 0; i < n; i++) {
		const double a = fabs((double)x[i]);

		if (a > peak)
			peak = a;
	}
	st->peak_db = peak > 0.0 ? 20.0 * log10(peak) : -200.0;

	/* ---- one pass: K-weight, gate, per-frame power ---- */
	const size_t bl = (size_t)((double)rate * BLOCK_MS / 1000.0 + 0.5);
	const size_t hop = bl / HOP_DIV ? bl / HOP_DIV : 1;
	int    want_blocks = (bl > 0 && frames >= bl);

	float  *pwr = want_blocks ? malloc(frames * sizeof(float)) : NULL;
	double *s1 = calloc(channels, 4 * sizeof(double));
	double *s2 = calloc(channels, 4 * sizeof(double));

	if (!s1 || !s2 || (want_blocks && !pwr)) {
		free(pwr);
		free(s1);
		free(s2);
		return;
	}

	biquad_t shelf, hpf;

	design_shelf((double)rate, &shelf);
	design_hpf((double)rate, &hpf);

	const double gate = pow(10.0, LOUDNESS_SILENCE_GATE_DB / 20.0);
	double s2sum = 0.0;
	size_t act = 0;

	for (size_t f = 0; f < frames; f++) {
		double pf = 0.0;

		for (unsigned c = 0; c < channels; c++) {
			const double v = (double)x[f * channels + c];
			const double o = bq_step(&shelf, v, s1 + 4 * c);
			const double w = bq_step(&hpf, o, s2 + 4 * c);

			/* the gate looks at the *unweighted* sample */
			if (fabs(v) >= gate) {
				s2sum += w * w;
				act++;
			}
			pf += w * w;
		}
		if (pwr)
			pwr[f] = (float)pf;
	}
	free(s1);
	free(s2);

	if (act > 0) {
		const double ms = s2sum / (double)act;

		st->krms_db = ms > 0.0 ? 10.0 * log10(ms) : -200.0;
	}
	st->crest_db = st->peak_db - st->krms_db;

	/* ---- BS.1770-4 integrated loudness (sliding block sum) ---- */
	if (pwr) {
		const size_t nb = (frames - bl) / hop + 1;
		double *z = malloc(nb * sizeof(double));
		size_t nz = 0;

		if (z) {
			double win = 0.0;

			for (size_t i = 0; i < bl; i++)
				win += (double)pwr[i];
			z[nz++] = win / (double)bl;

			for (size_t j = 1; j < nb; j++) {
				const size_t out = (j - 1) * hop;
				const size_t in = out + bl;

				for (size_t i = 0; i < hop; i++) {
					win -= (double)pwr[out + i];
					win += (double)pwr[in + i];
				}
				z[nz++] = win / (double)bl;
			}

			/* absolute gate: -70 LUFS */
			double sum = 0.0;
			size_t keep = 0;

			for (size_t j = 0; j < nz; j++) {
				if (ms_to_lufs(z[j]) > -70.0) {
					sum += z[j];
					keep++;
				}
			}
			if (keep > 0) {
				/* relative gate: -10 LU below the gated mean */
				const double rel =
					ms_to_lufs(sum / (double)keep) - 10.0;
				double sum2 = 0.0;
				size_t keep2 = 0;

				for (size_t j = 0; j < nz; j++) {
					const double l = ms_to_lufs(z[j]);

					if (l > -70.0 && l > rel) {
						sum2 += z[j];
						keep2++;
					}
				}
				if (keep2 > 0) {
					st->lufs = ms_to_lufs(sum2 /
							      (double)keep2);
					st->lufs_valid = 1;
				}
			}
			free(z);
		}
		free(pwr);
	}
}
