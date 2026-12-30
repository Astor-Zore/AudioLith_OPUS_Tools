/*
 * audio_decode.h — decode any format miniaudio supports into float PCM,
 * keeping the source sample rate (and optionally the source channels).
 */
#ifndef AUDIO_DECODE_H
#define AUDIO_DECODE_H

#include <stddef.h>

typedef struct {
	float *	 samples;   /* interleaved if channels > 1 */
	size_t	 n;         /* total floats = frames * channels */
	unsigned rate;
	unsigned channels;
} pcm_buf_t;

/* mono_mixdown != 0 -> 1 channel, else keep the source channel count.
 * Returns 0 on success; the caller frees out->samples. */
int  audio_decode(const char *path, int mono_mixdown, pcm_buf_t *out);
void audio_decode_free(pcm_buf_t *p);

#endif
