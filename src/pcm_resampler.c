/*
 * pcm_resampler.c — windowed-sinc resampler (direct form, 96 taps,
 * symmetric Blackman window).
 *
 * For each output sample at output-time n we evaluate the continuous-time
 * reconstruction  x(t) = sum_k x[k] * h(t - k),  with
 *   h(x) = 2*fc*sinc(2*fc*x) * w(x / TAPS_HALF)
 * where fc = 0.94 * 0.5 * min(in_rate, out_rate) / in_rate is the
 * anti-alias cutoff of the *lower* Nyquist (slightly lowered to give the
 * transition band room inside the window width), and w is a symmetric
 * Blackman. Direct evaluation (not polyphase tables) — perfectly fine
 * offline: a 10 s clip at 44.1k costs ~1 s of CPU.
 */
#include "pcm_resampler.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAPS_HALF 48 /* taps each side = 96 taps total */
#define CUTOFF_MARGIN 0.94 /* fold cutoff slightly below Nyquist */
#define SINC_ZERO 1e-9 /* |x| below this counts as exact zero */
#define MAX_PHASES 2048 /* above this, fall back to direct evaluation */

static float blackman(float x /* -1..1, 0 at center */)
{
	/* symmetric Blackman: w(0)=1, w(±1)=0
	 * = 0.42 + 0.5·cos(πx) + 0.08·cos(2πx) */
	const float a0 = 0.42f, a1 = 0.5f, a2 = 0.08f;
	return a0 + a1 * cosf((float)M_PI * x) +
	       a2 * cosf(2.0f * (float)M_PI * x);
}

static double kernel_tap(double d, double fc)
{
	const double s = 2.0 * fc * d;
	double sinc = 1.0;

	if (fabs(s) > SINC_ZERO)
		sinc = sin(M_PI * s) / (M_PI * s);
	const double w = blackman((float)(d / (double)TAPS_HALF));

	return 2.0 * fc * sinc * w;
}

static unsigned long gcd_u(unsigned long a, unsigned long b)
{
	while (b) {
		unsigned long t = a % b;

		a = b;
		b = t;
	}
	return a;
}

size_t pcm_resampler_out_len(size_t n_in, unsigned in_rate,
			     unsigned out_rate)
{
	if (n_in == 0)
		return 0;
	/* round to nearest output sample */
	return (size_t)(((double)n_in * (double)out_rate /
			(double)in_rate) +
			0.5);
}

size_t pcm_resampler_run(const float *in, size_t n_in,
			 unsigned in_rate, unsigned out_rate,
			 float *out, size_t n_out_max)
{
	if (in == NULL || out == NULL || n_in == 0 || in_rate == 0 ||
	    out_rate == 0)
		return 0;

	const size_t n_out = pcm_resampler_out_len(n_in, in_rate, out_rate);
	if (n_out > n_out_max)
		return 0; /* caller buffer too small */

	/* input-time step between two consecutive output samples */
	const double step = (double)in_rate / (double)out_rate;

	/* anti-alias cutoff in cycles per input-sample, folded slightly
	 * below the lower Nyquist so the transition band fits in the
	 * window width (96-tap Blackman => ~80 dB stopband) */
	const double fc = CUTOFF_MARGIN * 0.5 *
			 fmin((double)in_rate, (double)out_rate) /
			 (double)in_rate;

	/* the fractional input position repeats with this period, so the 96
	 * kernel taps can be tabulated instead of calling sin()/cos() per tap
	 * (44.1k -> 16k: 160 phases) */
	const size_t width = 2 * TAPS_HALF + 1;
	unsigned long g = gcd_u((unsigned long)in_rate, (unsigned long)out_rate);
	size_t period = g ? (size_t)((unsigned long)out_rate / g) : 0;
	double *tab = NULL;

	if (period > 0 && period <= MAX_PHASES) {
		tab = malloc(period * width * sizeof(double));
		if (tab) {
			for (size_t r = 0; r < period; r++) {
				const double tr = (double)r * step;
				const double frac = tr - floor(tr);

				for (long m = -TAPS_HALF; m <= TAPS_HALF; m++)
					tab[r * width + (size_t)(m + TAPS_HALF)] =
						kernel_tap(frac + (double)m, fc);
			}
		}
	}

	for (size_t n = 0; n < n_out; n++) {
		/* position of output sample n measured in input samples */
		const double t = (double)n * step;

		/* window range: [t - TAPS_HALF, t + TAPS_HALF] */
		long k0 = (long)ceil(t - (double)TAPS_HALF);
		long k1 = (long)floor(t + (double)TAPS_HALF);
		if (k0 < 0)
			k0 = 0;
		if (k1 > (long)n_in - 1)
			k1 = (long)n_in - 1;

		double acc = 0.0;

		if (tab) {
			const long i0 = (long)floor(t);
			const double *row = tab + (n % period) * width;

			for (long k = k0; k <= k1; k++)
				acc += in[k] * row[i0 - k + TAPS_HALF];
		} else {
			for (long k = k0; k <= k1; k++)
				acc += in[k] * kernel_tap(t - (double)k, fc);
		}
		out[n] = (float)acc;
	}
	free(tab);

	return n_out;
}
