/*
 * pcm_resampler.h — high quality mono PCM resampler (windowed-sinc, direct form)
 *
 * Designed for the Clover prompt-sound pipeline: arbitrary input sample rate
 * -> 16 kHz. Anti-alias filtered (Blackman-windowed sinc, 64 taps), so no
 * audible aliasing when downsampling (e.g. 44.1k -> 16k).
 */
#ifndef PCM_RESAMPLER_H
#define PCM_RESAMPLER_H

#include <stddef.h>

/*
 * Resample mono float PCM from in_rate to out_rate.
 *
 * in       : input samples (mono, float)
 * n_in     : input sample count
 * in_rate  : input sample rate (Hz)
 * out_rate : output sample rate (Hz)
 * out      : output buffer, capacity must be >= pcm_resampler_out_len(n_in, in_rate, out_rate)
 * n_out_max: capacity of `out`
 *
 * Returns number of output samples written.
 */
size_t pcm_resampler_run(const float *in, size_t n_in,
			  unsigned in_rate, unsigned out_rate,
			  float *out, size_t n_out_max);

/* exact (rounded) number of output samples the resampler will produce */
size_t pcm_resampler_out_len(size_t n_in, unsigned in_rate, unsigned out_rate);

#endif /* PCM_RESAMPLER_H */
