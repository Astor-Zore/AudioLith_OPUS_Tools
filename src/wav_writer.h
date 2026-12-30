/*
 * wav_writer.h — minimal 16-bit PCM mono WAV writer
 */
#ifndef WAV_WRITER_H
#define WAV_WRITER_H

#include <stdint.h>
#include <stdio.h>

/* write samples as a RIFF WAV (PCM16, mono). returns 0 on success */
int wav_writer_write(const char *path, unsigned sample_rate,
		     const int16_t *samples, size_t n_samples);

/* same, but with an explicit channel count: samples are interleaved
 * (n_frames * channels entries). returns 0 on success */
int wav_writer_write_ex(const char *path, unsigned sample_rate,
			unsigned channels, const int16_t *samples,
			size_t n_frames);

#endif /* WAV_WRITER_H */
