/*
 * cli_common.c — small helpers shared by the two command line tools.
 */
#include "cli_common.h"

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

int parse_db(const char *s, double *out)
{
	char buf[64];
	size_t n = strlen(s);
	const char *end = s + n;

	if (n >= 4 && !strcasecmp(end - 4, "dbfs"))
		end -= 4;
	else if (n >= 2 && !strcasecmp(end - 2, "db"))
		end -= 2;

	size_t k = (size_t)(end - s);

	if (k == 0 || k >= sizeof(buf))
		return -1;
	memcpy(buf, s, k);
	buf[k] = '\0';

	char *ep = NULL;
	double v = strtod(buf, &ep);

	if (!ep || *ep)
		return -1;
	*out = v;
	return 0;
}

int parse_gain(const char *s, double *gain_db)
{
	size_t n = strlen(s);

	if ((n >= 4 && !strcasecmp(s + n - 4, "dbfs")) ||
	    (n >= 2 && !strcasecmp(s + n - 2, "db"))) {
		double v;

		if (parse_db(s, &v) != 0)
			return -1;
		*gain_db = v;
		return 0;
	}

	char *ep = NULL;
	double m = strtod(s, &ep);

	if (!ep || *ep || !(m > 0.0))
		return -1;
	*gain_db = 20.0 * log10(m);
	return 0;
}

int mkdir_p(const char *path)
{
	char  tmp[4096];
	char *p;

	if (strlen(path) >= sizeof(tmp))
		return -1;
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

int is_audio_ext(const char *name)
{
	const char *ext = strrchr(name, '.');
	static const char *ok[] = {"wav", "mp3", "flac", "ogg", "opus",
				   "aac", "m4a", "mp4",  "wv",  "aiff",
				   "aif", NULL};
	char lower[16];

	if (!ext)
		return 0;
	snprintf(lower, sizeof(lower), "%s", ext + 1);
	for (char *p = lower; *p; p++)
		*p = (*p >= 'A' && *p <= 'Z') ? *p + 32 : *p;
	for (int i = 0; ok[i]; i++)
		if (strcmp(lower, ok[i]) == 0)
			return 1;
	return 0;
}

int write_all(const char *path, const void *data, size_t n)
{
	FILE *f = fopen(path, "wb");

	if (!f) {
		fprintf(stderr, "ERROR: cannot write %s\n", path);
		return -1;
	}
	if (n && fwrite(data, 1, n, f) != n) {
		fclose(f);
		return -1;
	}
	fclose(f);
	return 0;
}

int walk_audio_dir(const char *in_root, const char *out_root,
		   const char *rel_prefix, int make_dirs,
		   audio_file_fn fn, void *ctx, int *ok, int *failed)
{
	DIR *d = opendir(in_root);

	if (!d) {
		fprintf(stderr, "ERROR: cannot open %s\n", in_root);
		return -1;
	}

	struct dirent *ent;

	while ((ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
			continue;

		char in_path[2048], out_path[2048], sub[2048];
		struct stat sb;

		snprintf(in_path, sizeof(in_path), "%s/%s", in_root,
			 ent->d_name);
		if (stat(in_path, &sb) != 0)
			continue;

		if (S_ISDIR(sb.st_mode)) {
			snprintf(out_path, sizeof(out_path), "%s/%s", out_root,
				 ent->d_name);
			if (make_dirs)
				mkdir_p(out_path);
			if (rel_prefix && *rel_prefix)
				snprintf(sub, sizeof(sub), "%s/%s", rel_prefix,
					 ent->d_name);
			else
				snprintf(sub, sizeof(sub), "%s", ent->d_name);
			walk_audio_dir(in_path, out_path, sub, make_dirs, fn,
				      ctx, ok, failed);
			continue;
		}
		if (!is_audio_ext(ent->d_name))
			continue;

		char label[1024];

		if (rel_prefix && *rel_prefix)
			snprintf(label, sizeof(label), "%s/%s", rel_prefix,
				 ent->d_name);
		else
			snprintf(label, sizeof(label), "%s", ent->d_name);

		if (fn(in_path, out_root, ent->d_name, label, ctx) == 0)
			(*ok)++;
		else
			(*failed)++;
	}
	closedir(d);
	return 0;
}
