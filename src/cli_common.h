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

/* Called once per audio file found by walk_audio_dir().  in_path is the file,
 * out_dir the mirrored output directory, rel_name the file name, label the
 * path relative to the walk root (used in reports). 0 = success. */
typedef int (*audio_file_fn)(const char *in_path, const char *out_dir,
			     const char *rel_name, const char *label,
			     void *ctx);

/* Recursive walk over the audio files under in_root, mirroring the directory
 * tree into out_root.  Output subdirectories are created only when
 * make_dirs != 0.  *ok / *failed are bumped per file.  0 = walk ok. */
int  walk_audio_dir(const char *in_root, const char *out_root,
		    const char *rel_prefix, int make_dirs,
		    audio_file_fn fn, void *ctx, int *ok, int *failed);

#endif
