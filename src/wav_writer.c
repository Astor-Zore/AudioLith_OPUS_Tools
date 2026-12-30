#include "wav_writer.h"
#include <string.h>

static void put_u32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
	p[2] = (v >> 16) & 0xff;
	p[3] = (v >> 24) & 0xff;
}
static void put_u16(uint8_t *p, uint16_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
}

int wav_writer_write_ex(const char *path, unsigned sample_rate,
			unsigned channels, const int16_t *samples,
			size_t n_frames)
{
	if (channels < 1 || channels > 8)
		return -1;

	FILE *f = fopen(path, "wb");
	if (!f)
		return -1;

	const uint32_t block_align = channels * 2;
	const uint32_t data_bytes = (uint32_t)(n_frames * block_align);

	uint8_t hdr[44];
	memcpy(hdr, "RIFF", 4);
	put_u32(hdr + 4, 36 + data_bytes);
	memcpy(hdr + 8, "WAVE", 4);
	memcpy(hdr + 12, "fmt ", 4);
	put_u32(hdr + 16, 16);	  /* PCM chunk size */
	put_u16(hdr + 20, 1);	  /* PCM */
	put_u16(hdr + 22, (uint16_t)channels);
	put_u32(hdr + 24, sample_rate);
	put_u32(hdr + 28, sample_rate * block_align); /* byte rate */
	put_u16(hdr + 32, (uint16_t)block_align);	/* block align */
	put_u16(hdr + 34, 16);				/* bits */
	memcpy(hdr + 36, "data", 4);
	put_u32(hdr + 40, data_bytes);

	if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
	    (data_bytes > 0 &&
	     fwrite(samples, 1, data_bytes, f) != data_bytes)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	return 0;
}

int wav_writer_write(const char *path, unsigned sample_rate,
		     const int16_t *samples, size_t n_samples)
{
	return wav_writer_write_ex(path, sample_rate, 1, samples, n_samples);
}
