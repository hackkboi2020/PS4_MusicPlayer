#include <stdlib.h>
#include <string.h>
#include "codecs.h"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_SIMD
#include "../third_party/dr_flac.h"
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "../third_party/dr_wav.h"
struct stb_vorbis;
extern "C" {
typedef struct stb_vorbis stb_vorbis;
typedef struct { unsigned int sample_rate; int channels; unsigned int setup_memory_required; unsigned int setup_temp_memory_required; unsigned int temp_memory_required; int max_frame_size; } stb_vorbis_info;
stb_vorbis *stb_vorbis_open_memory(const unsigned char *data, int len, int *error, void *alloc_buffer);
stb_vorbis_info stb_vorbis_get_info(stb_vorbis *f);
unsigned int stb_vorbis_stream_length_in_samples(stb_vorbis *f);
int stb_vorbis_get_samples_short_interleaved(stb_vorbis *f, int channels, short *buffer, int num_shorts);
int stb_vorbis_seek(stb_vorbis *f, unsigned int sample_number);
void stb_vorbis_close(stb_vorbis *f);
}
struct Dec { int fmt, ch; drflac *fl; drwav wav; stb_vorbis *vb; short *tmp; int tmpFrames; };
static short *scratch(Dec *d, int frames) { if (d->tmpFrames < frames) { free(d->tmp); d->tmp = (short *)malloc((size_t)frames * d->ch * 2); d->tmpFrames = frames; } return d->tmp; }
Dec *decOpen(int fmt, const unsigned char *data, size_t len, int *hz, int *ch, long long *total) {
    Dec *d = (Dec *)calloc(1, sizeof(Dec)); d->fmt = fmt;
    if (fmt == F_FLAC) { d->fl = drflac_open_memory(data, len, NULL); if (!d->fl) { free(d); return 0; } d->ch = d->fl->channels; *hz = d->fl->sampleRate; *total = (long long)d->fl->totalPCMFrameCount; }
    else if (fmt == F_WAV) { if (!drwav_init_memory(&d->wav, data, len, NULL)) { free(d); return 0; } d->ch = d->wav.channels; *hz = d->wav.sampleRate; *total = (long long)d->wav.totalPCMFrameCount; }
    else if (fmt == F_OGG) { int err = 0; d->vb = stb_vorbis_open_memory(data, (int)len, &err, NULL); if (!d->vb) { free(d); return 0; } stb_vorbis_info in = stb_vorbis_get_info(d->vb); d->ch = in.channels; *hz = in.sample_rate; *total = (long long)stb_vorbis_stream_length_in_samples(d->vb); }
    else { free(d); return 0; }
    if (d->ch < 1) { decClose(d); return 0; } *ch = d->ch; return d;
}
int decRead(Dec *d, short *out, int frames) {
    short *src = d->ch == 2 ? out : scratch(d, frames); int got = 0;
    if (d->fmt == F_FLAC) got = (int)drflac_read_pcm_frames_s16(d->fl, frames, src);
    else if (d->fmt == F_WAV) got = (int)drwav_read_pcm_frames_s16(&d->wav, frames, src);
    else got = stb_vorbis_get_samples_short_interleaved(d->vb, d->ch, src, frames * d->ch);
    if (d->ch == 1) { for (int i = got - 1; i >= 0; i--) { out[i * 2] = src[i]; out[i * 2 + 1] = src[i]; } }
    else if (d->ch > 2) { for (int i = 0; i < got; i++) { out[i * 2] = src[i * d->ch]; out[i * 2 + 1] = src[i * d->ch + 1]; } }
    return got;
}
bool decSeek(Dec *d, long long f) {
    if (d->fmt == F_FLAC) return drflac_seek_to_pcm_frame(d->fl, (drflac_uint64)f); if (d->fmt == F_WAV) return drwav_seek_to_pcm_frame(&d->wav, (drwav_uint64)f); return stb_vorbis_seek(d->vb, (unsigned int)f) != 0;
}
void decClose(Dec *d) { if (!d) return; if (d->fl) drflac_close(d->fl); if (d->fmt == F_WAV) drwav_uninit(&d->wav); if (d->vb) stb_vorbis_close(d->vb); free(d->tmp); free(d); }
