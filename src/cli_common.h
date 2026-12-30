/*
 * cli_common.h — small helpers shared by the two command line tools.
 */
#ifndef CLI_COMMON_H
#define CLI_COMMON_H

#include <stddef.h>

/* "−20.5" / "-20.5dB" / "-20.5dBFS" -> dB value. 0 ok, -1 bad. */
int  parse_db(const char *s, double *out);

/* bare number = linear multiplier (>0), "dB"/"dBFS" suffix = decibels. */
int  parse_gain(const char *s, double *gain_db);

/* recursive mkdir -p. 0 ok. */
int  mkdir_p(const char *path);

/* 1 if the name has an audio extension we accept. */
int  is_audio_ext(const char *name);

/* write the whole buffer, creating nothing. 0 ok. */
int  write_all(const char *path, const void *data, size_t n);

#endif
