/*
 * audio_decode.c — miniaudio-backed decode to float PCM at the native rate.
 */
#include "audio_decode.h"

#include <stdio.h>
#include <stdlib.h>

/* pull in miniaudio as a single translation unit (decoders only) */
#define MA_NO_ENGINE
#define MA_NO_DEVICE_IO
#define MA_NO_GENERATION
#define MA_IMPLEMENTATION

#include "miniaudio.h"

int audio_decode(const char *path, int mono_mixdown, pcm_buf_t *out)
{
	ma_decoder_config cfg = ma_decoder_config_init(
		ma_format_f32, mono_mixdown ? 1 : 0 /*0=keep source chans*/,
		0 /*keep native rate*/);
	ma_decoder dec;
	ma_result  r = ma_decoder_init_file(path, &cfg, &dec);

	if (r != MA_SUCCESS) {
		fprintf(stderr, "ERROR: cannot decode %s (ma err %d)\n", path,
			(int)r);
		return -1;
	}

	unsigned rate = 0, chans = 1;
	{
		ma_format  fmt;
		ma_uint32  ch;

		ma_decoder_get_data_format(&dec, &fmt, &ch, &rate, NULL, 0);
		if (ch > 0)
			chans = ch;
	}

	/* `len` and `cap` are counted in *floats*; ma_decoder_read_pcm_frames()
	 * takes and returns *frames*, so divide by the channel count before
	 * asking for more than one frame. */
	size_t cap = 1 << 20; /* in floats, grows below */
	size_t len = 0;       /* in floats */
	float *buf = malloc(cap * sizeof(float));
	ma_uint64 got = 0;

	if (!buf) {
		ma_decoder_uninit(&dec);
		return -1;
	}
	for (;;) {
		if (cap - len < chans) { /* no room for one whole frame */
			float *nb = realloc(buf, cap * 2 * sizeof(float));

			if (!nb) {
				free(buf);
				ma_decoder_uninit(&dec);
				fprintf(stderr,
					"ERROR: out of memory decoding %s\n",
					path);
				return -1;
			}
			buf = nb;
			cap *= 2;
		}
		ma_uint64 want = (ma_uint64)((cap - len) / chans);

		r = ma_decoder_read_pcm_frames(&dec, buf + len, want, &got);
		if (got > 0)
			len += (size_t)got * chans;
		if (got == 0 || (r != MA_SUCCESS && r != MA_AT_END))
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

void audio_decode_free(pcm_buf_t *p)
{
	if (p) {
		free(p->samples);
		p->samples = NULL;
		p->n = 0;
	}
}
