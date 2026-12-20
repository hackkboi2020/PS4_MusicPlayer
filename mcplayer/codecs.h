#pragma once
#include <stddef.h>
enum { F_MP3 = 0, F_FLAC = 1, F_OGG = 2, F_WAV = 3, F_M4A = 4, F_BAD = 5 };
struct Dec;
// Decoders for whole files held in memory. All output is interleaved stereo 16-bit.
Dec *decOpen(int fmt, const unsigned char *data, size_t len, int *hz, int *ch, long long *totalFrames);
int decRead(Dec *d, short *out, int frames);   // frames written, 0 at the end
bool decSeek(Dec *d, long long frame);
void decClose(Dec *d);
