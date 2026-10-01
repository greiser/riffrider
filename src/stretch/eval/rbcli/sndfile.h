/* Minimal libsndfile 1.x declarations (subset used by Rubber Band's CLI,
 * main/main.cpp). Values match libsndfile's sndfile.h. Linked against the
 * libsndfile DLL shipped with the python "soundfile" package. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int64_t sf_count_t;
typedef struct SNDFILE_tag SNDFILE;
typedef struct SF_INFO { sf_count_t frames; int samplerate; int channels; int format; int sections; int seekable; } SF_INFO;
typedef struct SF_FORMAT_INFO { int format; const char *name; const char *extension; } SF_FORMAT_INFO;
enum { SFM_READ = 0x10, SFM_WRITE = 0x20, SFM_RDWR = 0x30 };
enum { SF_FORMAT_WAV = 0x010000, SF_FORMAT_PCM_16 = 0x0002, SF_FORMAT_PCM_24 = 0x0003, SF_FORMAT_FLOAT = 0x0006 };
enum { SFC_GET_FORMAT_MAJOR_COUNT = 0x1030, SFC_GET_FORMAT_MAJOR = 0x1031 };
SNDFILE *sf_open(const char *path, int mode, SF_INFO *sfinfo);
int sf_close(SNDFILE *sndfile);
const char *sf_strerror(SNDFILE *sndfile);
int sf_command(SNDFILE *sndfile, int command, void *data, int datasize);
sf_count_t sf_readf_float(SNDFILE *sndfile, float *ptr, sf_count_t frames);
sf_count_t sf_writef_float(SNDFILE *sndfile, const float *ptr, sf_count_t frames);
sf_count_t sf_seek(SNDFILE *sndfile, sf_count_t frames, int whence);
#ifdef __cplusplus
}
#endif
