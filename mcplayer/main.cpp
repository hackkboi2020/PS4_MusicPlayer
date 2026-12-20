// Wave Player for PS4 (OpenOrbis) v1.0 - Jellyfin music player with synced lyrics, Mornye-style now-playing screen
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <ctype.h>
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/AudioOut.h>
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <orbis/ImeDialog.h>
#include <orbis/CommonDialog.h>
#include <orbis/Http.h>
#include <orbis/Ssl.h>
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "../third_party/stb_image.h"
#include "../third_party/stb_truetype.h"
#include "../third_party/minimp3.h"
#include "codecs.h"

#define W 1920
#define H 1080
typedef uint32_t u32;
typedef uint8_t u8;

static double nowS() { return sceKernelGetProcessTime() / 1e6; }
static float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
static float easeOut(float t) { t = clamp01(t); return 1 - powf(1 - t, 3); }
static float easeInOut(float t) { t = clamp01(t); return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }
static float easeBack(float t) { t = clamp01(t); float c1 = 1.70158f, c3 = c1 + 1; return 1 + c3 * powf(t - 1, 3) + c1 * powf(t - 1, 2); }
static double g_t0 = 0, g_anim = 0;

// ---------------------------------------------------------------- drawing
struct Img { int w, h; u32 *px; };
static u32 *bb = 0, *bgBlur = 0, *bgDefault = 0, *bgPrev = 0;
static int cx0 = 0, cy0 = 0, cx1 = W, cy1 = H;
static inline u32 mix(u32 d, u32 s, int a) {
    if (a >= 255) return 0xFF000000 | (s & 0xFFFFFF);
    if (a <= 0) return d;
    int ia = 255 - a;
    u32 r = (((d >> 16) & 255) * ia + ((s >> 16) & 255) * a + 127) / 255;
    u32 g = (((d >> 8) & 255) * ia + ((s >> 8) & 255) * a + 127) / 255;
    u32 b = ((d & 255) * ia + (s & 255) * a + 127) / 255;
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}
static void fillRect(int x, int y, int w, int h, u32 col, int a = 255) {
    int x0 = x < cx0 ? cx0 : x, y0 = y < cy0 ? cy0 : y, x1 = x + w > cx1 ? cx1 : x + w, y1 = y + h > cy1 ? cy1 : y + h;
    for (int j = y0; j < y1; j++) { u32 *p = bb + j * W; for (int i = x0; i < x1; i++) p[i] = mix(p[i], col, a); }
}
static void fillRound(int x, int y, int w, int h, int r, u32 col, int a = 255) {
    if (r * 2 > h) r = h / 2; if (r * 2 > w) r = w / 2;
    for (int j = 0; j < h; j++) {
        int yy = y + j; if (yy < cy0 || yy >= cy1) continue; int inset = 0;
        if (j < r || j >= h - r) { float dy = (j < r) ? (r - j - 0.5f) : (j - (h - r) + 0.5f); inset = (int)ceilf(r - sqrtf(fmaxf(0.f, (float)r * r - dy * dy))); }
        int x0 = x + inset, x1 = x + w - inset; if (x0 < cx0) x0 = cx0; if (x1 > cx1) x1 = cx1;
        u32 *p = bb + yy * W; for (int i = x0; i < x1; i++) p[i] = mix(p[i], col, a);
    }
}
static void fillTri(float ax, float ay, float bx, float by, float cx, float cy, u32 col, int a = 255) {
    int minx = (int)floorf(fminf(ax, fminf(bx, cx))), maxx = (int)ceilf(fmaxf(ax, fmaxf(bx, cx))), miny = (int)floorf(fminf(ay, fminf(by, cy))), maxy = (int)ceilf(fmaxf(ay, fmaxf(by, cy)));
    float d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy); if (fabsf(d) < 1e-6f) return;
    for (int y = miny; y <= maxy; y++) { if (y < cy0 || y >= cy1) continue;
        for (int x = minx; x <= maxx; x++) { if (x < cx0 || x >= cx1) continue;
            float px = x + 0.5f, py = y + 0.5f, l1 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / d, l2 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / d, l3 = 1 - l1 - l2;
            if (l1 >= 0 && l2 >= 0 && l3 >= 0) bb[y * W + x] = mix(bb[y * W + x], col, a); } }
}
static void fillCircle(int cx, int cy, int r, u32 col, int a = 255) {
    for (int y = -r; y <= r; y++) { int yy = cy + y; if (yy < cy0 || yy >= cy1) continue; int hw = (int)sqrtf((float)(r * r - y * y)); int x0 = cx - hw, x1 = cx + hw; if (x0 < cx0) x0 = cx0; if (x1 > cx1) x1 = cx1; for (int x = x0; x < x1; x++) bb[yy * W + x] = mix(bb[yy * W + x], col, a); }
}
static void blit(const Img &im, int dx, int dy, int dw, int dh, int alpha = 255) {
    if (!im.px || dw <= 0 || dh <= 0) return;
    for (int j = 0; j < dh; j++) {
        int y = dy + j; if (y < cy0 || y >= cy1) continue; int sy = (int)((int64_t)j * im.h / dh);
        for (int i = 0; i < dw; i++) {
            int x = dx + i; if (x < cx0 || x >= cx1) continue; int sx = (int)((int64_t)i * im.w / dw);
            u32 s = im.px[sy * im.w + sx]; int a = (s >> 24) & 255; if (alpha < 255) a = a * alpha / 255; if (a) bb[y * W + x] = mix(bb[y * W + x], s, a);
        }
    }
}
// resize (bilinear) + rounded corners
static Img makeCover(const u8 *rgba, int sw, int sh, int size, int radius) {
    Img im; im.w = im.h = size; im.px = (u32 *)malloc((size_t)size * size * 4);
    int side = sw < sh ? sw : sh, ox = (sw - side) / 2, oy = (sh - side) / 2;
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
        float fx = ox + (x + 0.5f) * side / size - 0.5f, fy = oy + (y + 0.5f) * side / size - 0.5f; int x0 = (int)floorf(fx), y0 = (int)floorf(fy); float tx = fx - x0, ty = fy - y0;
        int xa = x0 < 0 ? 0 : x0, ya = y0 < 0 ? 0 : y0, xb = x0 + 1 >= sw ? sw - 1 : x0 + 1, yb = y0 + 1 >= sh ? sh - 1 : y0 + 1; float c[3];
        for (int k = 0; k < 3; k++) { float a = rgba[(ya * sw + xa) * 4 + k], b = rgba[(ya * sw + xb) * 4 + k], c2 = rgba[(yb * sw + xa) * 4 + k], d = rgba[(yb * sw + xb) * 4 + k]; c[k] = (a * (1 - tx) + b * tx) * (1 - ty) + (c2 * (1 - tx) + d * tx) * ty; }
        int al = 255;
        if (radius > 0) { int cxp = x < radius ? radius : x >= size - radius ? size - radius - 1 : -1, cyp = y < radius ? radius : y >= size - radius ? size - radius - 1 : -1;
            if (cxp >= 0 && cyp >= 0) { float dx = x - cxp, dy = y - cyp, d2 = sqrtf(dx * dx + dy * dy); al = d2 <= radius - 1 ? 255 : d2 >= radius ? 0 : (int)((radius - d2) * 255); } }
        im.px[y * size + x] = ((u32)al << 24) | ((u32)c[0] << 16) | ((u32)c[1] << 8) | (u32)c[2];
    }
    return im;
}
// blurred, darkened full-screen background from a cover
static void makeBlurBg(const u8 *rgba, int sw, int sh, u32 *dst) {
    const int bw = 64, bh = 36; static float a[64 * 36 * 3], b[64 * 36 * 3];
    for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
        int x0 = x * sw / bw, x1 = (x + 1) * sw / bw, y0 = y * sh / bh, y1 = (y + 1) * sh / bh; if (x1 <= x0) x1 = x0 + 1; if (y1 <= y0) y1 = y0 + 1; float s[3] = {0, 0, 0}; int n = 0;
        for (int yy = y0; yy < y1 && yy < sh; yy += 2) for (int xx = x0; xx < x1 && xx < sw; xx += 2) { for (int k = 0; k < 3; k++) s[k] += rgba[(yy * sw + xx) * 4 + k]; n++; }
        for (int k = 0; k < 3; k++) a[(y * bw + x) * 3 + k] = n ? s[k] / n : 0;
    }
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) for (int k = 0; k < 3; k++) { float s = 0; int n = 0; for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) { int xx = x + dx, yy = y + dy; if (xx < 0 || yy < 0 || xx >= bw || yy >= bh) continue; s += a[(yy * bw + xx) * 3 + k]; n++; } b[(y * bw + x) * 3 + k] = s / n; }
        memcpy(a, b, sizeof a);
    }
    for (int y = 0; y < H; y++) { float fy = (y + 0.5f) * bh / H - 0.5f; int y0 = (int)floorf(fy); float ty = fy - y0; int ya = y0 < 0 ? 0 : y0, yb = y0 + 1 >= bh ? bh - 1 : y0 + 1;
        for (int x = 0; x < W; x++) { float fx = (x + 0.5f) * bw / W - 0.5f; int x0 = (int)floorf(fx); float tx = fx - x0; int xa = x0 < 0 ? 0 : x0, xb = x0 + 1 >= bw ? bw - 1 : x0 + 1; float c[3];
            for (int k = 0; k < 3; k++) { float p = a[(ya * bw + xa) * 3 + k], q = a[(ya * bw + xb) * 3 + k], r = a[(yb * bw + xa) * 3 + k], s = a[(yb * bw + xb) * 3 + k]; c[k] = ((p * (1 - tx) + q * tx) * (1 - ty) + (r * (1 - tx) + s * tx) * ty) * 0.52f + 6; }
            dst[y * W + x] = 0xFF000000 | ((u32)(c[0] > 255 ? 255 : c[0]) << 16) | ((u32)(c[1] > 255 ? 255 : c[1]) << 8) | (u32)(c[2] > 255 ? 255 : c[2]); } }
}

// ---------------------------------------------------------------- text (TrueType via stb_truetype)
static u8 *fontBuf[2]; static stbtt_fontinfo fi[2]; static bool fontsOK = false;
static bool loadFile(const char *path, u8 **out, long *len) {
    FILE *f = fopen(path, "rb"); if (!f) return false; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    *out = (u8 *)malloc(n); size_t g = fread(*out, 1, n, f); fclose(f); if (len) *len = n; return g == (size_t)n;
}
static bool loadFonts() {
    const char *p[2] = {"/app0/assets/fonts/DejaVuSans.ttf", "/app0/assets/fonts/DejaVuSans-Bold.ttf"};
    for (int i = 0; i < 2; i++) { if (!loadFile(p[i], &fontBuf[i], 0)) return false; if (!stbtt_InitFont(&fi[i], fontBuf[i], stbtt_GetFontOffsetForIndex(fontBuf[i], 0))) return false; }
    fontsOK = true; return true;
}
struct GC { int cp, px, font; int w, h, xo, yo, adv; u8 *bmp; bool used; };
#define GCN 6000
static GC gcache[GCN];
static GC *glyph(int font, u32 cp, int px) {
    if (!stbtt_FindGlyphIndex(&fi[font], cp)) cp = '?';
    unsigned h = (cp * 2654435761u ^ (unsigned)px * 40503u ^ (unsigned)font * 977u) % GCN;
    for (int i = 0; i < GCN; i++) {
        GC *g = &gcache[(h + i) % GCN];
        if (!g->used) {
            float sc = stbtt_ScaleForPixelHeight(&fi[font], (float)px); int adv, lsb; stbtt_GetCodepointHMetrics(&fi[font], cp, &adv, &lsb);
            g->bmp = stbtt_GetCodepointBitmap(&fi[font], 0, sc, cp, &g->w, &g->h, &g->xo, &g->yo); g->adv = (int)(adv * sc + 0.5f); g->cp = cp; g->px = px; g->font = font; g->used = true; return g;
        }
        if (g->cp == (int)cp && g->px == px && g->font == font) return g;
    }
    return &gcache[h];
}
static u32 nextCp(const u8 *&p) {
    u32 c = *p; if (c < 0x80) { p++; return c; }
    int n = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0; if (!n) { p++; return '?'; }
    u32 cp = c & (0x3F >> n); p++;
    for (int i = 0; i < n; i++) { if ((*p & 0xC0) != 0x80) return '?'; cp = (cp << 6) | (*p & 0x3F); p++; }
    return cp;
}
static int textW(const char *s, int px, int font = 0) {
    if (!fontsOK) return 0; int w = 0; const u8 *p = (const u8 *)s; while (*p) { u32 cp = nextCp(p); if (cp == '\n') continue; w += glyph(font, cp, px)->adv; } return w;
}
static int drawText(const char *s, int x, int y, int px, int font, u32 col, int alpha = 255) {
    if (!fontsOK) return 0; int asc, desc, gap; stbtt_GetFontVMetrics(&fi[font], &asc, &desc, &gap); int base = y + (int)(asc * stbtt_ScaleForPixelHeight(&fi[font], (float)px) + 0.5f);
    int x0 = x; const u8 *p = (const u8 *)s;
    while (*p) {
        u32 cp = nextCp(p); if (cp == '\n') continue; GC *g = glyph(font, cp, px);
        if (g->bmp) for (int j = 0; j < g->h; j++) { int yy = base + g->yo + j; if (yy < cy0 || yy >= cy1) continue;
            for (int i = 0; i < g->w; i++) { int xx = x + g->xo + i; if (xx < cx0 || xx >= cx1) continue; int a = g->bmp[j * g->w + i] * alpha / 255; if (a) bb[yy * W + xx] = mix(bb[yy * W + xx], col, a); } }
        x += g->adv;
    }
    return x - x0;
}
static void drawTextC(const char *s, int cx, int y, int px, int font, u32 col, int alpha = 255) { drawText(s, cx - textW(s, px, font) / 2, y, px, font, col, alpha); }
static void drawTextR(const char *s, int rx, int y, int px, int font, u32 col, int alpha = 255) { drawText(s, rx - textW(s, px, font), y, px, font, col, alpha); }
static void fitText(const char *s, int px, int font, int maxW, char *out, int cap) {
    if (textW(s, px, font) <= maxW) { strncpy(out, s, cap - 1); out[cap - 1] = 0; return; }
    int ell = textW("...", px, font); int n = 0; const u8 *p = (const u8 *)s; int w = 0;
    while (*p) { const u8 *q = p; u32 cp = nextCp(q); int a = glyph(font, cp, px)->adv; if (w + a + ell > maxW || n + (int)(q - p) + 4 >= cap) break; for (const u8 *r = p; r < q; r++) out[n++] = *r; w += a; p = q; }
    out[n] = 0; strcat(out, "...");
}
static void drawTextFit(const char *s, int x, int y, int px, int font, int maxW, u32 col, int alpha = 255) { char b[300]; fitText(s, px, font, maxW, b, sizeof b); drawText(b, x, y, px, font, col, alpha); }

// ---------------------------------------------------------------- audio output (PCM ring fed by the decoder thread)
#define PCM_FRAMES (48000 * 3)
static int16_t *pcm = 0; static volatile size_t pHead = 0, pTail = 0;
static volatile int paused = 0; static volatile uint64_t playedFrames = 0; static volatile float volume = 0.8f; static int audH = -1;
static inline size_t pcmAvail() { return (pHead + PCM_FRAMES - pTail) % PCM_FRAMES; }
static inline size_t pcmFree() { return PCM_FRAMES - 1 - pcmAvail(); }
static void *audioThread(void *) {
    static int16_t buf[256 * 2];
    for (;;) {
        for (int i = 0; i < 256; i++) {
            if (!paused && pHead != pTail) { float v = volume; buf[i * 2] = (int16_t)(pcm[pTail * 2] * v); buf[i * 2 + 1] = (int16_t)(pcm[pTail * 2 + 1] * v); pTail = (pTail + 1) % PCM_FRAMES; playedFrames++; }
            else { buf[i * 2] = buf[i * 2 + 1] = 0; }
        }
        sceAudioOutOutput(audH, buf);
    }
    return 0;
}
static void audioInit() {
    pcm = (int16_t *)calloc(PCM_FRAMES, 4);
    if (sceAudioOutInit() != 0) return;
    audH = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 256, 48000, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (audH < 0) return; pthread_t th; pthread_create(&th, NULL, audioThread, NULL); pthread_detach(th);
}

// ---------------------------------------------------------------- JSON helpers
static void put(char *out, int cap, char c) { int n = strlen(out); if (n < cap - 1) { out[n] = c; out[n + 1] = 0; } }
static void skipWs(const char *&p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; }
static void skipValue(const char *&p) {
    skipWs(p);
    if (*p == '"') { p++; while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; } if (*p) p++; return; }
    if (*p == '{' || *p == '[') { int d = 0; bool in = false;
        for (; *p; p++) { if (in) { if (*p == '\\' && p[1]) p++; else if (*p == '"') in = false; } else { if (*p == '"') in = true; else if (*p == '{' || *p == '[') d++; else if (*p == '}' || *p == ']') { d--; if (!d) { p++; break; } } } }
        return; }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
}
// parse a JSON string value (p at opening quote) appending UTF-8 to out (which must be zero-terminated); returns pointer after the closing quote
static const char *parseStr(const char *p, char *out, int cap) {
    int n = strlen(out); auto P = [&](char c) { if (n < cap - 1) { out[n++] = c; out[n] = 0; } };
    p++;
    while (*p && *p != '"') {
        u8 c = *p;
        if (c == '\\') {
            p++; c = *p; if (!c) break;
            if (c == 'n') { P('\n'); p++; } else if (c == 'r' || c == 't') p++;
            else if (c == 'u') { unsigned v = 0; int k = 1;
                for (; k <= 4 && p[k]; k++) { char h = p[k]; v <<= 4; v |= (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : 0; }
                p += k;
                if (v < 128) { if (v >= 32 || v == '\n') P((char)v); } else if (v >= 0xD800 && v <= 0xDFFF) { }
                else if (v < 0x800) { P((char)(0xC0 | (v >> 6))); P((char)(0x80 | (v & 0x3F))); }
                else { P((char)(0xE0 | (v >> 12))); P((char)(0x80 | ((v >> 6) & 0x3F))); P((char)(0x80 | (v & 0x3F))); } }
            else { P(c); p++; }
        } else { if (c >= 32 || c >= 0x80) P((char)c); p++; }
    }
    if (*p == '"') p++;
    return p;
}
static const char *topKey(const char *obj, const char *key) {  // value start of a top-level member of the object at obj
    const char *p = obj; skipWs(p); if (*p != '{') return 0; p++;
    for (;;) {
        skipWs(p); if (*p != '"') return 0; char k[40]; k[0] = 0; p = parseStr(p, k, sizeof k); skipWs(p); if (*p != ':') return 0; p++; skipWs(p);
        if (!strcmp(k, key)) return p; skipValue(p); skipWs(p); if (*p == ',') p++; else return 0;
    }
}
static const char *arrFirst(const char *v) { if (!v) return 0; skipWs(v); if (*v != '[') return 0; v++; skipWs(v); return *v == ']' ? 0 : v; }
static const char *arrNext(const char *cur) { const char *p = cur; skipValue(p); skipWs(p); if (*p != ',') return 0; p++; skipWs(p); return p; }
static void getStr(const char *obj, const char *key, char *out, int cap) { out[0] = 0; const char *v = topKey(obj, key); if (!v) return; if (*v == '"') parseStr(v, out, cap); else if (isdigit((u8)*v) || *v == '-') { int n = 0; while ((isdigit((u8)*v) || *v == '-' || *v == '.') && n < cap - 1) out[n++] = *v++; out[n] = 0; } }
static long long getNum(const char *obj, const char *key) { const char *v = topKey(obj, key); return v ? atoll(v) : 0; }
static void jsonEsc(const char *s, char *out, int cap) { int n = 0; for (; *s && n < cap - 3; s++) { if (*s == '"' || *s == '\\') out[n++] = '\\'; out[n++] = *s; } out[n] = 0; }
static void urlEnc(const char *s, char *out, int cap) { int n = 0; for (const u8 *p = (const u8 *)s; *p && n < cap - 4; p++) { if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out[n++] = *p; else { snprintf(out + n, 4, "%%%02X", *p); n += 3; } } out[n] = 0; }

// ---------------------------------------------------------------- HTTP (system sceHttp, HTTP and HTTPS)
static int httpCtx = -1, netPool = -1; static char authBase[200] = "MediaBrowser Client=\"Wave PS4\", Device=\"PlayStation 4\", DeviceId=\"wave-ps4-0001\", Version=\"1.0\"";
static int sslSkip(int, unsigned, void *const[], int, void *) { return 1; }
static bool httpInit() {
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET); sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP); sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL);
    sceNetInit(); netPool = sceNetPoolCreate("wnet", 256 * 1024, 0); if (netPool < 0) return false;
    int ssl = sceSslInit(304 * 1024); if (ssl < 0) return false; httpCtx = sceHttpInit(netPool, ssl, 1024 * 1024); return httpCtx >= 0;
}
struct HReq { int tpl, conn, req, status; };
typedef int (*fnTO)(int, uint32_t);
static bool hOpen(HReq &r, int method, const char *url, const char *token, const char *body, int recvSec) {
    r.tpl = r.conn = r.req = -1; r.status = 0;
    r.tpl = sceHttpCreateTemplate(httpCtx, "WavePS4/1.0", ORBIS_HTTP_VERSION_1_1, 1); if (r.tpl < 0) return false;
    sceHttpsSetSslCallback(r.tpl, sslSkip, NULL);
    r.conn = sceHttpCreateConnectionWithURL(r.tpl, url, 1); if (r.conn < 0) return false;
    size_t bl = body ? strlen(body) : 0;
    r.req = sceHttpCreateRequestWithURL(r.conn, method, url, bl); if (r.req < 0) return false;
    ((fnTO)sceHttpSetRecvTimeOut)(r.req, (uint32_t)recvSec * 1000000); sceHttpSetConnectTimeOut(r.req, 6000000); sceHttpSetResolveTimeOut(r.req, 4000000);
    char a[400]; if (token && token[0]) snprintf(a, sizeof a, "%s, Token=\"%s\"", authBase, token); else snprintf(a, sizeof a, "%s", authBase);
    sceHttpAddRequestHeader(r.req, "X-Emby-Authorization", a, 0);
    if (body) sceHttpAddRequestHeader(r.req, "Content-Type", "application/json", 0);
    if (sceHttpSendRequest(r.req, body, bl) < 0) return false;
    int st = 0; if (sceHttpGetStatusCode(r.req, &st) < 0) return false; r.status = st; return true;
}
static void hClose(HReq &r) { if (r.req >= 0) sceHttpDeleteRequest(r.req); if (r.conn >= 0) sceHttpDeleteConnection(r.conn); if (r.tpl >= 0) sceHttpDeleteTemplate(r.tpl); r.req = r.conn = r.tpl = -1; }
// GET/POST the whole body into a malloc'd, NUL-terminated buffer; returns NULL on failure (status in *status)
static char *httpAll(int method, const char *url, const char *token, const char *body, int cap, int *status, int *len = 0) {
    HReq r; *status = 0; if (!hOpen(r, method, url, token, body, 15)) { *status = r.status; hClose(r); return 0; }
    *status = r.status; if (r.status < 200 || r.status >= 300) { hClose(r); return 0; }
    char *buf = (char *)malloc(cap + 1); int n = 0;
    while (n < cap) { int g = sceHttpReadData(r.req, buf + n, cap - n > 65536 ? 65536 : cap - n); if (g <= 0) break; n += g; }
    buf[n] = 0; hClose(r); if (len) *len = n; return buf;
}

// ---------------------------------------------------------------- app state, config
static char toastMsg[120]; static double toastT = -100;
static void toast(const char *m) { snprintf(toastMsg, sizeof toastMsg, "%s", m); toastT = nowS() - g_t0; }
static int backend = 0;  // 0 = Jellyfin, 1 = Subsonic (Mornye Link, Navidrome, ...)
static char srvUrl[200], userName[64], accessToken[96], userId[64], subKey[100], subSalt[24], subToken[40];
struct Album { char id[48]; char cover[48]; char name[96]; char artist[96]; int year; int hasCover; };
struct QTrack { char id[48]; char cover[48]; char title[128]; char artist[128]; char album[128]; char albumId[48]; int durMs; int num; int orig; };
static Album *albums = 0; static volatile int nalb = 0, albState = 0;  // albState: 0 idle, 1 loading, 2 ready, 3 error
static char netErr[120];
static QTrack Q[512]; static volatile int nQ = 0; static int qPos = -1;
static QTrack T[512]; static volatile int nT = 0, tState = 0; static char tAlbumId[48], tAlbumCover[48];
static bool shuffleOn = false; static int repeatMode = 0, trMode = 0;  // repeat: 0 off, 1 all, 2 one; trMode: 0 off, 1 translation, 2 romanization
static bool isAuthed() { return backend == 0 ? accessToken[0] != 0 : (subKey[0] || subToken[0]); }
static void saveConfig() {
    mkdir("/data/wave", 0777); FILE *f = fopen("/data/wave/config.txt", "w"); if (!f) return;
    fprintf(f, "backend=%d\nurl=%s\nuser=%s\ntoken=%s\nuid=%s\nsubkey=%s\nsalt=%s\nsubtoken=%s\nvolume=%.2f\n", backend, srvUrl, userName, accessToken, userId, subKey, subSalt, subToken, volume); fclose(f);
}
static void loadConfig() {
    FILE *f = fopen("/data/wave/config.txt", "r"); if (!f) return; char line[400];
    while (fgets(line, sizeof line, f)) {
        int n = strlen(line); while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0; char *eq = strchr(line, '='); if (!eq) continue; *eq = 0; const char *v = eq + 1;
        if (!strcmp(line, "backend")) backend = atoi(v) ? 1 : 0; else if (!strcmp(line, "url")) strncpy(srvUrl, v, 199); else if (!strcmp(line, "user")) strncpy(userName, v, 63); else if (!strcmp(line, "token")) strncpy(accessToken, v, 95);
        else if (!strcmp(line, "uid")) strncpy(userId, v, 63); else if (!strcmp(line, "subkey")) strncpy(subKey, v, 99); else if (!strcmp(line, "salt")) strncpy(subSalt, v, 23); else if (!strcmp(line, "subtoken")) strncpy(subToken, v, 39);
        else if (!strcmp(line, "volume")) volume = atof(v);
    }
    fclose(f); if (volume < 0.f || volume > 1.f) volume = 0.8f;
}
static void md5(const u8 *msg, size_t len, u8 out[16]) {
    static u32 K[64]; static bool init = false; if (!init) { for (int i = 0; i < 64; i++) K[i] = (u32)(fabs(sin((double)(i + 1))) * 4294967296.0); init = true; }
    static const int S[64] = {7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
    u32 a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476; size_t nl = ((len + 8) / 64 + 1) * 64; u8 *buf = (u8 *)calloc(nl, 1); memcpy(buf, msg, len); buf[len] = 0x80; uint64_t bits = (uint64_t)len * 8; memcpy(buf + nl - 8, &bits, 8);
    for (size_t off = 0; off < nl; off += 64) {
        u32 M[16]; memcpy(M, buf + off, 64); u32 A = a0, B = b0, C = c0, D = d0;
        for (int i = 0; i < 64; i++) { u32 F; int g; if (i < 16) { F = (B & C) | (~B & D); g = i; } else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; } else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; } else { F = C ^ (B | ~D); g = (7 * i) % 16; }
            F = F + A + K[i] + M[g]; A = D; D = C; C = B; B = B + ((F << S[i]) | (F >> (32 - S[i]))); }
        a0 += A; b0 += B; c0 += C; d0 += D;
    }
    free(buf); memcpy(out, &a0, 4); memcpy(out + 4, &b0, 4); memcpy(out + 8, &c0, 4); memcpy(out + 12, &d0, 4);
}
static void md5hex(const char *s, char out[33]) { u8 h[16]; md5((const u8 *)s, strlen(s), h); for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", h[i]); }

// ---------------------------------------------------------------- lyrics model (Mornye enhanced LRC: word timing, voices, backing vocals, translations)
struct LWord { int s, e; char t[40]; int x, row, glue, w; };
struct LLine { int s, e, w0, wn, b0, bn, t0, tn, r0, rn, rowsM, rowsB, rowsT, rowsR, h, y, voice; };
struct Lyrics { LLine *lines; LWord *words; int nLines, nWords, laid, laidMode, totalH, hasTr, hasRo; };
static Lyrics LY[2]; static volatile int lyAct = 0, lyStatus = 0, lyGen = 0;  // lyStatus: 0 none, 1 loading, 2 synced, 3 not found, 4 unsynced
struct RawLine { int s, voice; char text[320], bg[320], tr[200], ro[200]; };
static int parseTag(const char *p, int open, int close, int *ms, const char **end) {  // [mm:ss.xx] or <mm:ss.xx>
    if (*p != open) return 0; const char *q = p + 1; if (!isdigit((u8)*q)) return 0; char *e; long mm = strtol(q, &e, 10); if (*e != ':') return 0; q = e + 1; if (!isdigit((u8)*q)) return 0;
    long ss = strtol(q, &e, 10); long frac = 0; q = e;
    if (*q == '.' || *q == ':') { q++; const char *d = q; frac = strtol(q, &e, 10); int nd = (int)(e - d); if (nd == 1) frac *= 100; else if (nd == 2) frac *= 10; else if (nd > 3) { while (nd-- > 3) frac /= 10; } q = e; }
    if (*q != close) return 0; *ms = (int)((mm * 60 + ss) * 1000 + frac); *end = q + 1; return 1;
}
struct TrRow { long long key; int kind; char text[200]; };
static int parseRaw(const char *txt, RawLine *RL, int cap, bool *synced) {
    static TrRow TR[600]; int nTr = 0, n = 0, lf = -1, lt = -1; bool anyTime = false; const char *p = txt;
    while (*p && n < cap - 4) {
        const char *ln = p; while (*p && *p != '\n') p++; int len = (int)(p - ln); if (*p == '\n') p++;
        char line[700]; if (len > 699) len = 699; memcpy(line, ln, len); line[len] = 0; while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = 0; if (!len) continue;
        if (!strncmp(line, "[x-", 3)) {
            int kind = 0; char *k = line + 3;
            if (!strncmp(k, "translated:", 11)) { kind = 1; k += 11; } else if (!strncmp(k, "romanized:", 10)) { kind = 2; k += 10; } else if (!strncmp(k, "romaji:", 7)) { kind = 2; k += 7; } else continue;
            char *colon = strchr(k, ':'); if (!colon || nTr >= 600) continue; char *val = colon + 1; int vl = strlen(val); if (vl && val[vl - 1] == ']') val[--vl] = 0;
            int c = 0; char *w = TR[nTr].text; for (const char *q = val; *q && c < 198; q++) { if (*q == '\\' && q[1] == 'n') { w[c++] = ' '; q++; } else if (*q == '\\' && q[1] == '\\') { w[c++] = '\\'; q++; } else w[c++] = *q; } w[c] = 0;
            TR[nTr].key = atoll(k); TR[nTr].kind = kind; nTr++; continue;
        }
        if (!strncmp(line, "[bg:", 4)) { char *b = line + 4; int bl = strlen(b); if (bl && b[bl - 1] == ']') b[--bl] = 0; for (int i = lf; i >= 0 && i <= lt; i++) { strncpy(RL[i].bg, b, 319); RL[i].bg[319] = 0; } continue; }
        int times[4], nt = 0; const char *q = line, *end;
        while (*q == '[') { int ms; if (parseTag(q, '[', ']', &ms, &end)) { if (nt < 4) times[nt++] = ms; q = end; } else { nt = -1; break; } }
        if (nt < 0) continue;
        while (*q == ' ') q++;
        int voice = 0; if ((q[0] == 'v' || q[0] == 'V') && (q[1] == '1' || q[1] == '2') && q[2] == ':') { voice = q[1] == '2'; q += 3; while (*q == ' ') q++; }
        if (nt == 0) { memset(&RL[n], 0, sizeof(RawLine)); RL[n].s = -1; strncpy(RL[n].text, q, 319); lf = lt = n; n++; continue; }
        anyTime = true; lf = n; for (int i = 0; i < nt && n < cap; i++) { memset(&RL[n], 0, sizeof(RawLine)); RL[n].s = times[i]; RL[n].voice = voice; strncpy(RL[n].text, q, 319); n++; } lt = n - 1;
    }
    if (anyTime) { int w2 = 0; for (int i = 0; i < n; i++) if (RL[i].s >= 0) { if (w2 != i) RL[w2] = RL[i]; w2++; } n = w2;
        for (int i = 1; i < n; i++) { if (RL[i - 1].s <= RL[i].s) continue; RawLine t = RL[i]; int j = i - 1; while (j >= 0 && RL[j].s > t.s) { RL[j + 1] = RL[j]; j--; } RL[j + 1] = t; } }
    *synced = anyTime;
    for (int k = 0; k < nTr; k++) {
        if (anyTime) { for (int i = 0; i < n; i++) if (RL[i].s == TR[k].key) { char *d = TR[k].kind == 1 ? RL[i].tr : RL[i].ro; if (!d[0]) { strncpy(d, TR[k].text, 199); d[199] = 0; } } }
        else if (TR[k].key >= 0 && TR[k].key < n) { char *d = TR[k].kind == 1 ? RL[TR[k].key].tr : RL[TR[k].key].ro; strncpy(d, TR[k].text, 199); d[199] = 0; }
    }
    return n;
}
static void addWord(Lyrics &L, int s, int e, const char *t, int len, int glue) {
    if (L.nWords >= 9000 || len <= 0) return; LWord &w = L.words[L.nWords++]; if (len > 39) len = 39; memcpy(w.t, t, len); w.t[len] = 0; w.s = s; w.e = e; w.glue = glue; w.x = w.row = w.w = 0;
}
static void addEstimated(Lyrics &L, const char *text, int s, int e, int baseGlue, bool exact) {  // split on spaces, time proportional to length
    const char *tok[80]; int tl[80]; int nt = 0; const char *p = text;
    while (*p && nt < 80) { while (*p == ' ') p++; if (!*p) break; tok[nt] = p; while (*p && *p != ' ') p++; tl[nt] = (int)(p - tok[nt]); nt++; }
    if (!nt) return; int D = e - s; int span; if (exact) { if (D > 3000) D = 3000; if (D < 60) D = 60; span = D; } else { if (D > 7500) D = 7500; if (D < 700) D = 700; span = (int)(D * 0.9f); }
    float tot = 0; for (int i = 0; i < nt; i++) tot += tl[i] + 1; float acc = 0;
    for (int i = 0; i < nt; i++) { int ws = s + (int)(span * acc / tot); acc += tl[i] + 1; int we = s + (int)(span * acc / tot); addWord(L, ws, we, tok[i], tl[i], (i == 0) ? baseGlue : 0); }
}
static void addPlain(Lyrics &L, const char *text) { const char *p = text; while (*p) { while (*p == ' ') p++; if (!*p) break; const char *t = p; while (*p && *p != ' ') p++; addWord(L, 0, 0, t, (int)(p - t), 0); } }
static void addTagged(Lyrics &L, const char *text, int s, int e, bool synced) {  // Mornye semantics: a word follows its start time, ends where the next time begins
    bool tagged = false; for (const char *q = text; *q; q++) { int m; const char *en; if (*q == '<' && parseTag(q, '<', '>', &m, &en)) { tagged = true; break; } }
    if (!tagged || !synced) { char clean[320]; int c = 0; for (const char *q = text; *q && c < 318; q++) { int m; const char *en; if (*q == '<' && parseTag(q, '<', '>', &m, &en)) { q = en - 1; continue; } clean[c++] = *q; } clean[c] = 0; if (synced) addEstimated(L, clean, s, e, 0, false); else addPlain(L, clean); return; }
    int st[80], ns = 0; char sx[80][64]; int curT = s; char buf[64]; int bl = 0; const char *q = text;
    auto push = [&]() { if (ns < 79 && (bl > 0 || ns > 0)) { st[ns] = curT; memcpy(sx[ns], buf, bl); sx[ns][bl] = 0; ns++; } bl = 0; };
    while (*q) { int m; const char *en; if (*q == '<' && parseTag(q, '<', '>', &m, &en)) { push(); curT = m; q = en; continue; } if (*q == '\\' && q[1] == '<') q++; if (bl < 62) buf[bl++] = *q; q++; }
    push();
    bool prevSpace = true;
    for (int k = 0; k < ns; k++) {
        const char *t = sx[k]; if (!t[0]) continue; int se = (k + 1 < ns) ? st[k + 1] : e; if (k + 1 >= ns && se > st[k] + 3000) se = st[k] + 3000; if (se <= st[k]) se = st[k] + 120;
        bool lead = t[0] == ' '; int tl = strlen(t); bool trail = t[tl - 1] == ' '; char tmp[64]; strcpy(tmp, t); addEstimated(L, tmp, st[k], se, (lead || prevSpace) ? 0 : 1, true); prevSpace = trail;
    }
}
static void buildLyrics(Lyrics &L, RawLine *RL, int n, bool synced) {
    L.nLines = L.nWords = 0; L.laid = 0; L.totalH = 0; L.hasTr = L.hasRo = 0;
    for (int i = 0; i < n && L.nLines < 500; i++) {
        RawLine &r = RL[i]; if (!r.text[0] && !r.bg[0]) continue; int s = synced ? r.s : 0, e = synced ? (i + 1 < n ? RL[i + 1].s : r.s + 6000) : 1000;
        LLine &ln = L.lines[L.nLines]; memset(&ln, 0, sizeof ln); ln.s = s; ln.e = e; ln.voice = r.voice;
        ln.w0 = L.nWords; if (r.text[0]) addTagged(L, r.text, s, e, synced); ln.wn = L.nWords - ln.w0;
        ln.b0 = L.nWords; if (r.bg[0]) addTagged(L, r.bg, s, e, synced); ln.bn = L.nWords - ln.b0;
        ln.t0 = L.nWords; if (r.tr[0]) addPlain(L, r.tr); ln.tn = L.nWords - ln.t0; if (ln.tn) L.hasTr = 1;
        ln.r0 = L.nWords; if (r.ro[0]) addPlain(L, r.ro); ln.rn = L.nWords - ln.r0; if (ln.rn) L.hasRo = 1;
        if (ln.wn > 0 || ln.bn > 0) L.nLines++;
    }
}
static int layoutBlock(Lyrics &L, int w0, int wn, int px, int font, int maxW, bool right) {  // returns number of rows
    if (wn <= 0) return 0; int sp = textW(" ", px, font), x = 0, row = 0;
    for (int k = 0; k < wn; k++) { LWord &w = L.words[w0 + k]; w.w = textW(w.t, px, font); int s2 = (k == 0 || w.glue) ? 0 : sp; if (x > 0 && x + s2 + w.w > maxW) { row++; x = 0; s2 = 0; } w.x = x + s2; w.row = row; x += s2 + w.w; }
    if (right) for (int r = 0; r <= row; r++) { int rw = 0; for (int k = 0; k < wn; k++) { LWord &w = L.words[w0 + k]; if (w.row == r && w.x + w.w > rw) rw = w.x + w.w; } int dx = maxW - rw; for (int k = 0; k < wn; k++) { LWord &w = L.words[w0 + k]; if (w.row == r) w.x += dx; } }
    return row + 1;
}
static void layoutLyrics(Lyrics &L, int mode) {  // UI thread (uses the glyph cache)
    const int maxW = 780; int y = 0;
    for (int i = 0; i < L.nLines; i++) {
        LLine &ln = L.lines[i]; bool right = ln.voice == 1; ln.rowsM = layoutBlock(L, ln.w0, ln.wn, 42, 1, maxW, right); ln.rowsB = layoutBlock(L, ln.b0, ln.bn, 30, 0, maxW, right);
        ln.rowsT = mode == 1 ? layoutBlock(L, ln.t0, ln.tn, 28, 0, maxW, right) : 0; ln.rowsR = mode == 2 ? layoutBlock(L, ln.r0, ln.rn, 26, 0, maxW, right) : 0;
        ln.h = ln.rowsM * 56 + (ln.rowsB ? ln.rowsB * 42 + 4 : 0) + (ln.rowsT ? ln.rowsT * 38 + 4 : 0) + (ln.rowsR ? ln.rowsR * 36 + 4 : 0) + 44; ln.y = y; y += ln.h;
    }
    L.totalH = y; L.laid = 1; L.laidMode = mode;
}

// ---------------------------------------------------------------- Subsonic / Mornye Link API
static void subAuthQuery(char *out, int cap) {
    char a[200]; if (subKey[0]) { urlEnc(subKey, a, sizeof a); snprintf(out, cap, "apiKey=%s&v=1.16.1&c=WavePS4&f=json", a); }
    else { urlEnc(userName, a, sizeof a); snprintf(out, cap, "u=%s&t=%s&s=%s&v=1.16.1&c=WavePS4&f=json", a, subToken, subSalt); }
}
static void subUrl(const char *method, const char *params, char *out, int cap) {
    char q[400]; subAuthQuery(q, sizeof q); snprintf(out, cap, "%s/rest/%s?%s%s%s", srvUrl, method, q, (params && params[0]) ? "&" : "", params ? params : "");
}
static const char *subRoot(const char *json) { return json ? topKey(json, "subsonic-response") : 0; }
static bool subOk(const char *root) { if (!root) return false; char st[16]; getStr(root, "status", st, 16); return !strcmp(st, "ok"); }
static char *subGet(const char *method, const char *params, int cap, int *status, const char **rootOut) {
    char url[900]; subUrl(method, params, url, sizeof url); char *r = httpAll(ORBIS_METHOD_GET, url, 0, 0, cap, status); if (!r) return 0;
    const char *root = subRoot(r); if (!subOk(root)) { *status = 1000; if (root) { const char *er = topKey(root, "error"); char m[100]; m[0] = 0; if (er) getStr(er, "message", m, 100); snprintf(netErr, sizeof netErr, "%s", m[0] ? m : "The server refused the request"); } free(r); return 0; }
    *rootOut = root; return r;
}
static void fillSubTrack(const char *obj, QTrack &t) {
    memset(&t, 0, sizeof t); getStr(obj, "id", t.id, 48); getStr(obj, "title", t.title, 128); getStr(obj, "artist", t.artist, 128); getStr(obj, "album", t.album, 128); getStr(obj, "albumId", t.albumId, 48); getStr(obj, "coverArt", t.cover, 48);
    t.durMs = (int)(getNum(obj, "duration") * 1000); t.num = (int)getNum(obj, "track"); if (!t.title[0]) getStr(obj, "name", t.title, 128);
}
static void fillTrack(const char *obj, QTrack &t) {  // Jellyfin item
    memset(&t, 0, sizeof t); getStr(obj, "Id", t.id, 48); getStr(obj, "Name", t.title, 128); getStr(obj, "Album", t.album, 128); getStr(obj, "AlbumId", t.albumId, 48);
    const char *ar = arrFirst(topKey(obj, "Artists")); int na = 0;
    for (; ar && na < 3; ar = arrNext(ar), na++) { if (*ar != '"') break; char tmp[100]; tmp[0] = 0; parseStr(ar, tmp, sizeof tmp); if (na) strncat(t.artist, ", ", 127 - strlen(t.artist)); strncat(t.artist, tmp, 127 - strlen(t.artist)); }
    if (!t.artist[0]) getStr(obj, "AlbumArtist", t.artist, 128);
    t.durMs = (int)(getNum(obj, "RunTimeTicks") / 10000); t.num = (int)getNum(obj, "IndexNumber"); strncpy(t.cover, t.albumId[0] ? t.albumId : t.id, 47);
}

// ---------------------------------------------------------------- cover cache, job queue
struct Cov { char key[96]; Img im; volatile int state; u32 stamp; };  // state: 0 empty, 1 loading, 2 ready, 3 failed
static Cov covs[64]; static u32 covClock = 0;
enum { J_LOGIN, J_ALBUMS, J_TRACKS, J_COVER, J_LYRICS, J_SHUFFLEALL };
struct Job { int type, n, gen; char a[72], b[96], pw[64], meta[420]; };
static Job jq[48]; static int jqH = 0, jqT = 0; static pthread_mutex_t jm = PTHREAD_MUTEX_INITIALIZER;
static void pushJob(const Job &j) { pthread_mutex_lock(&jm); if ((jqT + 1) % 48 != jqH) { jq[jqT] = j; jqT = (jqT + 1) % 48; } pthread_mutex_unlock(&jm); }
static u32 *pendingBg = 0; static char pendingBgFor[48];
static Cov *covGet(const char *id, int size) {
    if (!id || !id[0]) return 0; char key[96]; snprintf(key, sizeof key, "%s:%d", id, size);
    for (int i = 0; i < 64; i++) if (covs[i].state && !strcmp(covs[i].key, key)) { covs[i].stamp = ++covClock; return &covs[i]; }
    int v = -1; u32 best = 0xFFFFFFFF; for (int i = 0; i < 64; i++) { if (covs[i].state == 1) continue; if (covs[i].stamp < best) { best = covs[i].stamp; v = i; } }
    if (v < 0) return 0; Cov &c = covs[v]; if (c.im.px) { free(c.im.px); c.im.px = 0; }
    strcpy(c.key, key); c.stamp = ++covClock; c.state = 1; Job j; memset(&j, 0, sizeof j); j.type = J_COVER; j.n = size; strncpy(j.a, id, 71); strncpy(j.b, key, 95); pushJob(j); return &c;
}
static void doLogin(Job &j) {
    char url[300]; int st = 0;
    if (backend == 0) {
        char u[140], pw[140], body[400]; jsonEsc(userName, u, sizeof u); jsonEsc(j.pw, pw, sizeof pw); snprintf(body, sizeof body, "{\"Username\":\"%s\",\"Pw\":\"%s\"}", u, pw); snprintf(url, sizeof url, "%s/Users/AuthenticateByName", srvUrl);
        char *r = httpAll(ORBIS_METHOD_POST, url, 0, body, 200000, &st);
        if (!r) { snprintf(netErr, sizeof netErr, st == 401 ? "Wrong username or password" : st ? "Server answered %d" : "Can't reach the server", st); albState = 3; return; }
        char tok[96], id[64]; getStr(r, "AccessToken", tok, 96); const char *us = topKey(r, "User"); id[0] = 0; if (us) getStr(us, "Id", id, 64); free(r);
        if (!tok[0] || !id[0]) { snprintf(netErr, sizeof netErr, "Unexpected login reply"); albState = 3; return; }
        strcpy(accessToken, tok); strcpy(userId, id);
    } else {
        if (!subKey[0]) { u32 seed = (u32)sceKernelGetProcessTime() ^ 0x9E3779B9u; for (int i = 0; i < 12; i++) { seed = seed * 1664525u + 1013904223u; subSalt[i] = "0123456789abcdef"[(seed >> 24) & 15]; } subSalt[12] = 0; char buf[200], hex[33]; snprintf(buf, sizeof buf, "%s%s", j.pw, subSalt); md5hex(buf, hex); strncpy(subToken, hex, 39); }
        char base[200]; strncpy(base, srvUrl, 199); base[199] = 0; bool explicitScheme = !strncmp(base, "http://", 7) || !strncmp(base, "https://", 8); const char *host = explicitScheme ? strstr(base, "://") + 3 : base; char cand[2][220]; int nc = 0;
        if (explicitScheme) snprintf(cand[nc++], 220, "%s", base); else { snprintf(cand[nc++], 220, "https://%s", host); snprintf(cand[nc++], 220, "http://%s", host); }
        bool ok = false; int lastSt = 0;
        for (int i = 0; i < nc && !ok; i++) { strncpy(srvUrl, cand[i], 199); const char *root = 0; char *r = subGet("ping", "", 100000, &st, &root); if (r) { free(r); ok = true; } else lastSt = st; }
        if (!ok) { if (lastSt == 1000) { } else snprintf(netErr, sizeof netErr, (lastSt == 401 || lastSt == 403) ? "Wrong API key or password" : lastSt ? "Server answered %d" : "Can't reach the server (is Mornye running and sharing?)", lastSt); albState = 3; subToken[0] = 0; return; }
    }
    saveConfig(); Job a; memset(&a, 0, sizeof a); a.type = J_ALBUMS; pushJob(a);
}
static void authFailed(int st) {
    if (st == 401 || st == 403 || (backend == 1 && st == 1000)) { if (backend == 0) accessToken[0] = 0; else { subKey[0] = 0; subToken[0] = 0; } snprintf(netErr, sizeof netErr, "Session expired, connect again"); }
    else if (st != 1000) snprintf(netErr, sizeof netErr, st ? "Server answered %d" : "Can't reach the server", st);
}
static void doAlbums() {
    albState = 1; if (!albums) albums = (Album *)calloc(2000, sizeof(Album)); int n = 0;
    if (backend == 0) {
        char url[500]; snprintf(url, sizeof url, "%s/Items?userId=%s&IncludeItemTypes=MusicAlbum&Recursive=true&SortBy=SortName&SortOrder=Ascending&Limit=2000&Fields=PrimaryImageAspectRatio&EnableUserData=false&ImageTypeLimit=1&EnableImageTypes=Primary", srvUrl, userId);
        int st = 0; char *r = httpAll(ORBIS_METHOD_GET, url, accessToken, 0, 8 * 1024 * 1024, &st); if (!r) { authFailed(st); albState = 3; return; }
        for (const char *e = arrFirst(topKey(r, "Items")); e && n < 2000; e = arrNext(e)) {
            if (*e != '{') break; Album &a = albums[n]; memset(&a, 0, sizeof a); getStr(e, "Id", a.id, 48); getStr(e, "Name", a.name, 96); getStr(e, "AlbumArtist", a.artist, 96); a.year = (int)getNum(e, "ProductionYear");
            const char *it = topKey(e, "ImageTags"); a.hasCover = it && topKey(it, "Primary"); if (a.hasCover) strncpy(a.cover, a.id, 47); if (a.id[0]) n++;
        }
        free(r);
    } else {
        for (int off = 0; n < 2000; off += 500) {
            char p[120]; snprintf(p, sizeof p, "type=alphabeticalByName&size=500&offset=%d", off); int st = 0; const char *root = 0; char *r = subGet("getAlbumList2", p, 8 * 1024 * 1024, &st, &root); if (!r) { if (!n) { authFailed(st); albState = 3; return; } break; }
            const char *list = topKey(root, "albumList2"); int got = 0;
            for (const char *e = arrFirst(list ? topKey(list, "album") : 0); e && n < 2000; e = arrNext(e)) {
                if (*e != '{') break; Album &a = albums[n]; memset(&a, 0, sizeof a); getStr(e, "id", a.id, 48); getStr(e, "name", a.name, 96); if (!a.name[0]) getStr(e, "title", a.name, 96); getStr(e, "artist", a.artist, 96); a.year = (int)getNum(e, "year"); getStr(e, "coverArt", a.cover, 48); if (!a.cover[0]) strncpy(a.cover, a.id, 47); a.hasCover = 1; got++; if (a.id[0]) n++;
            }
            free(r); if (got < 500) break;
        }
    }
    nalb = n; albState = 2;
}
static void doTracks(Job &j) {
    tState = 1; static QTrack tmp[512]; int n = 0;
    if (backend == 0) {
        char url[600]; snprintf(url, sizeof url, "%s/Items?userId=%s&ParentId=%s&IncludeItemTypes=Audio&SortBy=ParentIndexNumber,IndexNumber,SortName&SortOrder=Ascending&Limit=500&EnableUserData=false", srvUrl, userId, j.a);
        int st = 0; char *r = httpAll(ORBIS_METHOD_GET, url, accessToken, 0, 4 * 1024 * 1024, &st); if (!r) { tState = 3; return; }
        for (const char *e = arrFirst(topKey(r, "Items")); e && n < 512; e = arrNext(e)) { if (*e != '{') break; fillTrack(e, tmp[n]); tmp[n].orig = n; if (tmp[n].id[0]) n++; } free(r);
    } else {
        char p[120]; snprintf(p, sizeof p, "id=%s", j.a); int st = 0; const char *root = 0; char *r = subGet("getAlbum", p, 4 * 1024 * 1024, &st, &root); if (!r) { tState = 3; return; }
        const char *al = topKey(root, "album"); for (const char *e = arrFirst(al ? topKey(al, "song") : 0); e && n < 512; e = arrNext(e)) { if (*e != '{') break; fillSubTrack(e, tmp[n]); if (!tmp[n].albumId[0]) strncpy(tmp[n].albumId, j.a, 47); if (!tmp[n].cover[0]) strncpy(tmp[n].cover, tAlbumCover, 47); tmp[n].orig = n; if (tmp[n].id[0]) n++; } free(r);
    }
    if (strcmp(j.a, tAlbumId)) return; memcpy(T, tmp, sizeof(QTrack) * n); nT = n; tState = 2;
}
static void startQueueFrom(QTrack *src, int n, int first, bool shuf);
static void doShuffleAll() {
    static QTrack tmp[512]; int n = 0;
    if (backend == 0) {
        char url[600]; snprintf(url, sizeof url, "%s/Items?userId=%s&IncludeItemTypes=Audio&Recursive=true&SortBy=Random&Limit=200&EnableUserData=false", srvUrl, userId);
        int st = 0; char *r = httpAll(ORBIS_METHOD_GET, url, accessToken, 0, 4 * 1024 * 1024, &st); if (!r) { toast("Couldn't load songs"); return; }
        for (const char *e = arrFirst(topKey(r, "Items")); e && n < 200; e = arrNext(e)) { if (*e != '{') break; fillTrack(e, tmp[n]); tmp[n].orig = n; if (tmp[n].id[0]) n++; } free(r);
    } else {
        int st = 0; const char *root = 0; char *r = subGet("getRandomSongs", "size=200", 4 * 1024 * 1024, &st, &root); if (!r) { toast("Couldn't load songs"); return; }
        const char *rs = topKey(root, "randomSongs"); for (const char *e = arrFirst(rs ? topKey(rs, "song") : 0); e && n < 200; e = arrNext(e)) { if (*e != '{') break; fillSubTrack(e, tmp[n]); tmp[n].orig = n; if (tmp[n].id[0]) n++; } free(r);
    }
    if (n) startQueueFrom(tmp, n, 0, true); else toast("No songs found");
}
static void doCover(Job &j) {
    Cov *c = 0; for (int i = 0; i < 64; i++) if (covs[i].state == 1 && !strcmp(covs[i].key, j.b)) c = &covs[i]; if (!c) return;
    char url[900]; int st = 0, len = 0;
    if (backend == 0) snprintf(url, sizeof url, "%s/Items/%s/Images/Primary?maxWidth=%d&maxHeight=%d&quality=90", srvUrl, j.a, j.n, j.n); else { char p[160]; char enc[120]; urlEnc(j.a, enc, sizeof enc); snprintf(p, sizeof p, "id=%s&size=%d", enc, j.n); subUrl("getCoverArt", p, url, sizeof url); }
    char *data = httpAll(ORBIS_METHOD_GET, url, backend == 0 ? accessToken : 0, 0, 6 * 1024 * 1024, &st, &len); if (!data) { c->state = 3; return; }
    int w = 0, h = 0, ch = 0; u8 *px = stbi_load_from_memory((u8 *)data, len, &w, &h, &ch, 4); free(data); if (!px) { c->state = 3; return; }
    if (j.n >= 500) { u32 *nb = (u32 *)malloc((size_t)W * H * 4); makeBlurBg(px, w, h, nb); pthread_mutex_lock(&jm); if (pendingBg) free(pendingBg); pendingBg = nb; strncpy(pendingBgFor, j.a, 47); pthread_mutex_unlock(&jm); }
    c->im = makeCover(px, w, h, j.n, j.n / 16); stbi_image_free(px); c->state = 2;
}
static void tagFmt(int ms, char *o) { int cs = (ms % 1000) / 10, s = ms / 1000; snprintf(o, 16, "<%02d:%02d.%02d>", s / 60, s % 60, cs); }
static void doLyrics(Job &j) {
    if (!LY[0].lines) for (int i = 0; i < 2; i++) { LY[i].lines = (LLine *)calloc(500, sizeof(LLine)); LY[i].words = (LWord *)calloc(9000, sizeof(LWord)); }
    Lyrics &L = LY[1 - lyAct]; RawLine *RL = (RawLine *)malloc(sizeof(RawLine) * 620); int n = 0; bool synced = false, found = false; int st = 0;
    if (backend == 1) {
        char p[120], enc[120]; urlEnc(j.a, enc, sizeof enc); snprintf(p, sizeof p, "id=%s", enc); const char *root = 0; char *r = subGet("getLyricsBySongId", p, 2 * 1024 * 1024, &st, &root);
        if (r) {
            const char *ll = topKey(root, "lyricsList"); const char *pick = 0;
            for (const char *e = arrFirst(ll ? topKey(ll, "structuredLyrics") : 0); e; e = arrNext(e)) { if (*e != '{') break; if (!pick) pick = e; const char *sy = topKey(e, "synced"); if (sy && *sy == 't') { pick = e; break; } }
            if (pick) {
                const char *raw = topKey(pick, "mornyeRaw"); char *big = (char *)calloc(1, 90000);
                if (raw && *raw == '"') { parseStr(raw, big, 90000); n = parseRaw(big, RL, 620, &synced); if (n) found = true; }
                if (!found) {  // plain OpenSubsonic lines, with word cues when the server has them
                    bool any = false; n = 0; const char *sy = topKey(pick, "synced"); bool isSynced = sy && *sy == 't';
                    for (const char *e = arrFirst(topKey(pick, "line")); e && n < 610; e = arrNext(e)) {
                        if (*e != '{') break; memset(&RL[n], 0, sizeof(RawLine)); RL[n].s = isSynced ? (int)getNum(e, "start") : -1; if (RL[n].s >= 0 || !isSynced) any = true;
                        const char *cue = topKey(e, "cue"); if (cue && *cue == '[') { char t[16]; int pos = 0; for (const char *c = arrFirst(cue); c && pos < 280; c = arrNext(c)) { if (*c != '{') break; tagFmt((int)getNum(c, "start"), t); pos += snprintf(RL[n].text + pos, 320 - pos, "%s", t); char w[64]; getStr(c, "value", w, 64); pos += snprintf(RL[n].text + pos, 320 - pos, "%s", w); if (c) { long long en = getNum(c, "end"); if (en > 0) { const char *nx = arrNext(c); if (!nx) { tagFmt((int)en, t); pos += snprintf(RL[n].text + pos, 320 - pos, "%s", t); } } } } }
                        else getStr(e, "value", RL[n].text, 320);
                        n++;
                    }
                    if (n && any) { found = true; synced = isSynced; }
                }
                free(big);
            }
            free(r);
        }
    } else {
        char url[500]; snprintf(url, sizeof url, "%s/Audio/%s/Lyrics", srvUrl, j.a); char *r = httpAll(ORBIS_METHOD_GET, url, accessToken, 0, 1024 * 1024, &st);
        if (r) { bool anyStart = false; for (const char *e = arrFirst(topKey(r, "Lyrics")); e && n < 610; e = arrNext(e)) { if (*e != '{') break; memset(&RL[n], 0, sizeof(RawLine)); getStr(e, "Text", RL[n].text, 319); const char *sv = topKey(e, "Start"); if (sv) { RL[n].s = (int)(atoll(sv) / 10000); anyStart = true; } else RL[n].s = -1; n++; } free(r); if (n) { found = true; synced = anyStart; } }
    }
    if (!found) {  // LRCLIB, searched with the same metadata Mornye uses: artist, title, album, duration
        char ar[200], ti[260], al[260], meta[420]; strncpy(meta, j.meta, 419); meta[419] = 0; char *t1 = strchr(meta, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : 0; if (t1) *t1 = 0; if (t2) *t2 = 0;
        urlEnc(meta, ar, sizeof ar); urlEnc(t1 ? t1 + 1 : "", ti, sizeof ti); urlEnc(t2 ? t2 + 1 : "", al, sizeof al);
        char u2[900]; snprintf(u2, sizeof u2, "https://lrclib.net/api/get?artist_name=%s&track_name=%s&album_name=%s&duration=%d", ar, ti, al, j.n / 1000); char *lr = httpAll(ORBIS_METHOD_GET, u2, 0, 0, 1024 * 1024, &st);
        if (!lr) { snprintf(u2, sizeof u2, "https://lrclib.net/api/search?artist_name=%s&track_name=%s", ar, ti); lr = httpAll(ORBIS_METHOD_GET, u2, 0, 0, 3 * 1024 * 1024, &st); }
        if (lr) {
            const char *obj = lr; skipWs(obj); if (*obj == '[') obj = arrFirst(obj);
            if (obj && *obj == '{') {
                char *big = (char *)calloc(1, 90000); const char *sy = topKey(obj, "syncedLyrics");
                if (sy && *sy == '"') { parseStr(sy, big, 90000); n = parseRaw(big, RL, 620, &synced); if (n && synced) found = true; }
                if (!found) { big[0] = 0; const char *pl = topKey(obj, "plainLyrics"); if (pl && *pl == '"') { parseStr(pl, big, 90000); n = parseRaw(big, RL, 620, &synced); if (n) found = true; } }
                free(big);
            }
            free(lr);
        }
    }
    if (j.gen != lyGen) { free(RL); return; }
    if (found) { buildLyrics(L, RL, n, synced); if (L.nLines) { lyAct = 1 - lyAct; lyStatus = synced ? 2 : 4; } else lyStatus = 3; } else lyStatus = 3;
    free(RL);
}
static void *workerThread(void *) {
    for (;;) {
        Job j; bool have = false; pthread_mutex_lock(&jm); if (jqH != jqT) { j = jq[jqH]; jqH = (jqH + 1) % 48; have = true; } pthread_mutex_unlock(&jm);
        if (!have) { usleep(15000); continue; }
        switch (j.type) { case J_LOGIN: doLogin(j); break; case J_ALBUMS: doAlbums(); break; case J_TRACKS: doTracks(j); break; case J_COVER: doCover(j); break; case J_LYRICS: doLyrics(j); break; case J_SHUFFLEALL: doShuffleAll(); break; }
    }
    return 0;
}

// ---------------------------------------------------------------- streaming + decoding (MP3 streamed; FLAC / OGG / WAV buffered and decoded from memory)
#define SRING (3 * 1024 * 1024)
static u8 *sring = 0; static volatile size_t sHead = 0, sTail = 0; static volatile int sEof = 0, sGen = -1, reqGen = 0, streamErr = 0, trackEnded = 0, startOffsetMs = 0, reqSkipMs = 0, curFmt = F_MP3, decAck = 0, seekReq = -1;
static u8 *fileBuf = 0; static volatile size_t fileLen = 0, fileCap = 0; static volatile int fileDone = 0; static volatile long long dlTotal = 0;
static volatile int fmtHz = 0, fmtKbps = 0; static volatile int fmtId = 0;
static char reqUrl[900]; static pthread_mutex_t sm = PTHREAD_MUTEX_INITIALIZER;
static void streamUrl(const QTrack &t, char *url, int cap) {
    if (backend == 0) snprintf(url, cap, "%s/Audio/%s/universal?UserId=%s&DeviceId=wave-ps4-0001&MaxStreamingBitrate=320000&Container=mp3&TranscodingContainer=mp3&TranscodingProtocol=http&AudioCodec=mp3&StartTimeTicks=%lld&api_key=%s", srvUrl, t.id, userId, (long long)startOffsetMs * 10000, accessToken);
    else { char enc[120], p[200]; urlEnc(t.id, enc, sizeof enc); snprintf(p, sizeof p, "id=%s&format=mp3&maxBitRate=320&estimateContentLength=true", enc); subUrl("stream", p, url, cap); }
}
static void startStream(const QTrack &t, int startMs) {
    pthread_mutex_lock(&sm); startOffsetMs = startMs; reqSkipMs = (backend == 1) ? startMs : 0; streamUrl(t, reqUrl, sizeof reqUrl); trackEnded = 0; streamErr = 0; seekReq = -1; reqGen++; pthread_mutex_unlock(&sm);
}
static int detectFmt(const u8 *b, int n) {
    if (n >= 4 && !memcmp(b, "fLaC", 4)) return F_FLAC; if (n >= 4 && !memcmp(b, "OggS", 4)) return F_OGG; if (n >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WAVE", 4)) return F_WAV;
    if (n >= 8 && !memcmp(b + 4, "ftyp", 4)) return F_M4A; if (n >= 1 && (b[0] == '{' || b[0] == '<')) return F_BAD; return F_MP3;
}
typedef int (*fnCL)(int, int *, uint64_t *);
static void ringPush(const u8 *d, size_t g) { size_t first = SRING - sHead; if (g < first) first = g; memcpy(sring + sHead, d, first); if (g > first) memcpy(sring, d + first, g - first); __asm__ volatile("" ::: "memory"); sHead = (sHead + g) % SRING; }
static void *streamThread(void *) {
    int myGen = 0; static u8 chunk[32768];
    for (;;) {
        if (reqGen == myGen) { usleep(15000); continue; }
        char url[900]; pthread_mutex_lock(&sm); strcpy(url, reqUrl); myGen = reqGen; pthread_mutex_unlock(&sm);
        for (int w = 0; w < 300 && decAck != myGen && reqGen == myGen; w++) usleep(2000);  // the decoder lets go of the old buffers first
        sHead = sTail = 0; sEof = 0; sGen = -1; fileDone = 0; fileLen = 0; dlTotal = 0; if (fileBuf) { free(fileBuf); fileBuf = 0; fileCap = 0; }
        HReq r; bool ok = hOpen(r, ORBIS_METHOD_GET, url, 0, 0, 20);
        if (!ok || r.status != 200) { streamErr = r.status ? r.status : -1; sEof = 1; curFmt = F_MP3; sGen = myGen; hClose(r); continue; }
        int g0 = sceHttpReadData(r.req, chunk, sizeof chunk); if (g0 <= 0) { streamErr = -1; sEof = 1; sGen = myGen; hClose(r); continue; }
        int fmt = detectFmt(chunk, g0);
        if (fmt == F_M4A) { streamErr = -3; sEof = 1; curFmt = F_M4A; sGen = myGen; hClose(r); continue; }
        if (fmt == F_BAD) { streamErr = -4; sEof = 1; curFmt = F_BAD; sGen = myGen; hClose(r); continue; }
        if (fmt == F_MP3) {
            curFmt = F_MP3; ringPush(chunk, g0); sGen = myGen;
            while (reqGen == myGen) { size_t freeS = SRING - 1 - ((sHead + SRING - sTail) % SRING); if (freeS < sizeof chunk) { usleep(8000); continue; } int g = sceHttpReadData(r.req, chunk, sizeof chunk); if (g <= 0) break; ringPush(chunk, g); }
            if (reqGen == myGen) sEof = 1;
        } else {
            int res = 0; uint64_t cl = 0; if (((fnCL)sceHttpGetResponseContentLength)(r.req, &res, &cl) >= 0 && res == 0) dlTotal = (long long)cl;
            size_t cap = dlTotal > 0 ? (size_t)dlTotal + 65536 : 8u << 20; if (cap > (300u << 20)) { streamErr = -5; sEof = 1; sGen = myGen; hClose(r); continue; }
            fileBuf = (u8 *)malloc(cap); if (!fileBuf) { streamErr = -5; sEof = 1; sGen = myGen; hClose(r); continue; } fileCap = cap; memcpy(fileBuf, chunk, g0); fileLen = g0; curFmt = fmt; sGen = myGen;
            bool fail = false;
            while (reqGen == myGen) {
                int g = sceHttpReadData(r.req, chunk, sizeof chunk); if (g <= 0) break;
                if (fileLen + g > fileCap) { size_t nc = fileCap * 2; if (nc > (300u << 20)) nc = 300u << 20; if (nc < fileLen + g) { fail = true; break; } u8 *nb = (u8 *)realloc(fileBuf, nc); if (!nb) { fail = true; break; } fileBuf = nb; fileCap = nc; }
                memcpy(fileBuf + fileLen, chunk, g); fileLen += g;
            }
            if (fail) streamErr = -5; if (reqGen == myGen) fileDone = 1;
        }
        hClose(r);
    }
    return 0;
}
struct Rs { double ph; float pl, pr; bool have; long long skip; };
static void pushRes(Rs &rs, const short *in, int frames, int ch, int hz) {  // linear resample to 48 kHz stereo into the PCM ring
    double step = hz / 48000.0;
    for (int i = 0; i < frames; i++) {
        float l = in[i * ch], r = ch > 1 ? in[i * ch + 1] : l; if (!rs.have) { rs.pl = l; rs.pr = r; rs.have = true; }
        while (rs.ph < 1.0) { if (rs.skip > 0) { rs.skip--; rs.ph += step; continue; } while (pcmFree() < 2) usleep(2000); float a = (float)rs.ph; pcm[pHead * 2] = (int16_t)(rs.pl + (l - rs.pl) * a); pcm[pHead * 2 + 1] = (int16_t)(rs.pr + (r - rs.pr) * a); __asm__ volatile("" ::: "memory"); pHead = (pHead + 1) % PCM_FRAMES; rs.ph += step; }
        rs.ph -= 1.0; rs.pl = l; rs.pr = r;
    }
}
static void *decodeThread(void *) {
    mp3dec_t d; mp3dec_init(&d); static u8 mb[20000]; int mlen = 0, dGen = 0, dFmt = F_MP3; bool wait = false; Rs rs; memset(&rs, 0, sizeof rs); static short out[MINIMP3_MAX_SAMPLES_PER_FRAME]; static short sbuf[4096 * 2];
    Dec *dec = 0; bool opened = false; int decHz = 44100;
    for (;;) {
        int g = reqGen;
        if (g != dGen) { dGen = g; mp3dec_init(&d); mlen = 0; memset(&rs, 0, sizeof rs); rs.skip = (long long)reqSkipMs * 48; if (dec) { decClose(dec); dec = 0; } opened = false; pTail = pHead; playedFrames = 0; fmtHz = fmtKbps = 0; wait = true; decAck = dGen; }
        if (wait) { if (sGen == dGen) { wait = false; dFmt = curFmt; fmtId = dFmt; } else { usleep(5000); continue; } }
        if (dFmt == F_MP3) {
            while (mlen < (int)sizeof mb && sHead != sTail) { size_t availS = (sHead + SRING - sTail) % SRING, take = sizeof mb - mlen; if (take > availS) take = availS; size_t first = SRING - sTail; if (take < first) first = take; memcpy(mb + mlen, sring + sTail, first); if (take > first) memcpy(mb + mlen + first, sring, take - first); sTail = (sTail + take) % SRING; mlen += take; }
            bool eof = sEof && sHead == sTail;
            if (mlen < 4096 && !eof) { usleep(4000); continue; }
            if (mlen == 0 && eof) { if (pcmAvail() == 0 && !trackEnded && !streamErr) trackEnded = 1; usleep(20000); continue; }
            if (pcmFree() < 7000) { usleep(6000); continue; }
            mp3dec_frame_info_t info; int smp = mp3dec_decode_frame(&d, mb, mlen, out, &info);
            if (info.frame_bytes > 0) { memmove(mb, mb + info.frame_bytes, mlen - info.frame_bytes); mlen -= info.frame_bytes; } else { if (eof) mlen = 0; else if (mlen >= 4096) memmove(mb, mb + 1, --mlen); continue; }
            if (smp > 0) { fmtHz = info.hz; fmtKbps = info.bitrate_kbps; pushRes(rs, out, smp, info.channels, info.hz > 0 ? info.hz : 44100); }
        } else if (dFmt == F_M4A || dFmt == F_BAD) { usleep(30000); }
        else {
            if (!fileDone) { usleep(10000); continue; }
            if (!opened) {
                opened = true; int ch = 0; long long total = 0; dec = decOpen(dFmt, fileBuf, fileLen, &decHz, &ch, &total);
                if (!dec) { streamErr = -2; continue; } fmtHz = decHz; fmtKbps = total > 0 && decHz > 0 && fileLen ? (int)((double)fileLen * 8.0 / ((double)total / decHz) / 1000.0) : 0; memset(&rs, 0, sizeof rs);
                if (startOffsetMs > 0) decSeek(dec, (long long)startOffsetMs * decHz / 1000);
            }
            if (!dec) { usleep(30000); continue; }
            if (seekReq >= 0) { int ms = seekReq; seekReq = -1; decSeek(dec, (long long)ms * decHz / 1000); pTail = pHead; startOffsetMs = ms; playedFrames = 0; memset(&rs, 0, sizeof rs); }
            if (pcmFree() < 9000) { usleep(6000); continue; }
            int n = decRead(dec, sbuf, 2048); if (n <= 0) { if (pcmAvail() == 0 && !trackEnded) trackEnded = 1; usleep(20000); continue; }
            pushRes(rs, sbuf, n, 2, decHz);
        }
    }
    return 0;
}

// ---------------------------------------------------------------- playback control
static int posMs() { return startOffsetMs + (int)(playedFrames * 1000 / 48000); }
static void requestLyrics() {
    lyStatus = 1; lyGen++; if (qPos < 0) return; QTrack &t = Q[qPos]; Job j; memset(&j, 0, sizeof j); j.type = J_LYRICS; j.gen = lyGen; j.n = t.durMs; strncpy(j.a, t.id, 71);
    snprintf(j.meta, sizeof j.meta, "%.120s\t%.140s\t%.120s", t.artist, t.title, t.album); pushJob(j);
}
static char curCoverId[48];
static void playQ(int i, int startMs = 0) {
    if (i < 0 || i >= nQ) return; qPos = i; paused = 0; startStream(Q[i], startMs); if (!startMs) requestLyrics();
    const char *cid = Q[i].cover[0] ? Q[i].cover : (Q[i].albumId[0] ? Q[i].albumId : Q[i].id); if (strcmp(cid, curCoverId)) { strncpy(curCoverId, cid, 47); covGet(cid, 560); }
}
static void startQueueFrom(QTrack *src, int n, int first, bool shuf) {
    if (n > 512) n = 512; for (int i = 0; i < n; i++) { Q[i] = src[i]; Q[i].orig = i; } nQ = n; shuffleOn = shuf;
    if (shuf) { QTrack cur = Q[first]; for (int i = n - 1; i > 0; i--) { int j = rand() % (i + 1); QTrack t = Q[i]; Q[i] = Q[j]; Q[j] = t; } for (int i = 0; i < n; i++) if (!strcmp(Q[i].id, cur.id)) { QTrack t = Q[0]; Q[0] = Q[i]; Q[i] = t; break; } first = 0; }
    playQ(first);
}
static void toggleShuffle() {
    shuffleOn = !shuffleOn; if (qPos < 0) return;
    if (shuffleOn) { for (int i = nQ - 1; i > qPos + 1; i--) { int j = qPos + 1 + rand() % (i - qPos); QTrack t = Q[i]; Q[i] = Q[j]; Q[j] = t; } }
    else { for (int i = qPos + 2; i < nQ; i++) { QTrack t = Q[i]; int j = i - 1; while (j > qPos && Q[j].orig > t.orig) { Q[j + 1] = Q[j]; j--; } Q[j + 1] = t; } }
}
static void nextTrack(bool autoAdvance) {
    if (qPos < 0) return; if (repeatMode == 2 && autoAdvance) { playQ(qPos); return; }
    int n = qPos + 1; if (n >= nQ) { if (repeatMode == 1) n = 0; else { paused = 1; trackEnded = 0; return; } } playQ(n);
}
static void prevTrack() { if (qPos < 0) return; if (posMs() > 3500) { playQ(qPos); return; } int n = qPos - 1; if (n < 0) n = repeatMode == 1 ? nQ - 1 : 0; playQ(n); }
static void seekTo(int t) {
    if (qPos < 0) return; int dur = Q[qPos].durMs; if (t < 0) t = 0; if (dur && t > dur - 1500) t = dur - 1500; if (t < 0) t = 0;
    if (fmtId != F_MP3 && fmtId != F_M4A && fmtId != F_BAD && fileDone && !streamErr) { seekReq = t; return; }  // buffered formats seek in place
    playQ(qPos, t);
}
static void seekBy(int deltaMs) { if (qPos < 0) return; seekTo(posMs() + deltaMs); }
static const char *fmtName() { switch (fmtId) { case F_FLAC: return "FLAC"; case F_OGG: return "OGG"; case F_WAV: return "WAV"; default: return "MP3"; } }

// ---------------------------------------------------------------- video
static int video = -1, flipId = 0, curBuf = 0; static u32 *fb[2]; static OrbisKernelEqueue flipQ;
static bool videoInit() {
    video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0); if (video < 0) return false;
    if (sceKernelCreateEqueue(&flipQ, "waveflip") < 0) return false; sceVideoOutAddFlipEvent(flipQ, video, 0);
    size_t fsz = (size_t)W * H * 4, total = (fsz * 2 + 0x1FFFFF) / 0x200000 * 0x200000; off_t off; void *mem = 0;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), total, 0x200000, 3, &off) < 0) return false;
    if (sceKernelMapDirectMemory(&mem, total, 0x33, 0, off, 0x200000) < 0) return false;
    fb[0] = (u32 *)mem; fb[1] = (u32 *)((char *)mem + fsz);
    OrbisVideoOutBufferAttribute attr; sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, W, H, W);
    if (sceVideoOutRegisterBuffers(video, 0, (void **)fb, 2, &attr) != 0) return false; sceVideoOutSetFlipRate(video, 0); return true;
}
static void present() {
    memcpy(fb[curBuf], bb, (size_t)W * H * 4); sceVideoOutSubmitFlip(video, curBuf, ORBIS_VIDEO_OUT_FLIP_VSYNC, flipId);
    for (;;) { OrbisVideoOutFlipStatus st; OrbisKernelEvent ev; int cnt; sceVideoOutGetFlipStatus(video, &st); if (st.flipArg == flipId) break; if (sceKernelWaitEqueue(flipQ, &ev, 1, &cnt, 0) != 0) break; }
    curBuf ^= 1; flipId++;
}

// ---------------------------------------------------------------- UI
enum { S_SETUP, S_LIB, S_TRACKS, S_NOW };
static const u32 ACC = 0x7AA7FF;
static int screen = S_SETUP, prevScreen = S_LIB, setupFocus = 0, libSel = 0, trSel = 0, g_uid = 0; static bool splashDone = false; static double splashEnd = -1, bgBlend = 1, volShow = -10;
static float libScroll = 0, trScroll = 0, lyScroll = 0; static char edUrl[200], edUser[64], edPass[64], edKey[100]; static bool connecting = false;
static void fmtTime(int ms, char *o) { if (ms < 0) ms = 0; int s = ms / 1000; snprintf(o, 16, "%d:%02d", s / 60, s % 60); }
static void bakeDefaultBg() {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float t = y / (float)H, dx = (x - 300) / 1100.f, dy = (y - 120) / 800.f, g = expf(-(dx * dx + dy * dy)) * 0.55f;
        float r = 18 + (6 - 18) * t + g * 40, gg = 24 + (8 - 24) * t + g * 28, b = 52 + (22 - 52) * t + g * 70;
        bgDefault[y * W + x] = 0xFF000000 | ((u32)fminf(r, 255) << 16) | ((u32)fminf(gg, 255) << 8) | (u32)fminf(b, 255);
    }
}
static void drawBg() {
    if (bgBlend >= 1) { memcpy(bb, bgBlur, (size_t)W * H * 4); return; }
    int a = (int)(bgBlend * 256), ia = 256 - a;
    for (int i = 0; i < W * H; i++) { u32 p = bgPrev[i], q = bgBlur[i]; u32 r = (((p >> 16) & 255) * ia + ((q >> 16) & 255) * a) >> 8, g = (((p >> 8) & 255) * ia + ((q >> 8) & 255) * a) >> 8, b = ((p & 255) * ia + (q & 255) * a) >> 8; bb[i] = 0xFF000000 | (r << 16) | (g << 8) | b; }
}
static void drawToast(double t) {
    double a = t - toastT; if (a > 3.0 || a < 0) return; int al = a < 0.2 ? (int)(a / 0.2 * 255) : a > 2.6 ? (int)((3.0 - a) / 0.4 * 255) : 255;
    int w = textW(toastMsg, 26, 0) + 60; fillRound((W - w) / 2, 28, w, 56, 28, 0x000000, al * 190 / 255); drawTextC(toastMsg, W / 2, 40, 26, 0, 0xFFFFFF, al);
}
static void drawMini(double t) {
    if (qPos < 0) return; QTrack &q = Q[qPos]; int x = 200, y = 984, w = 1520, h = 76;
    fillRound(x, y, w, h, 20, 0x000000, 150); Cov *c = covGet(curCoverId, 300); if (c && c->state == 2) blit(c->im, x + 10, y + 10, 56, 56); else fillRound(x + 10, y + 10, 56, 56, 10, 0x444455, 255);
    drawTextFit(q.title, x + 84, y + 8, 28, 1, 800, 0xFFFFFF); drawTextFit(q.artist, x + 84, y + 42, 22, 0, 800, 0xBBBBBB);
    if (paused) { fillRect(x + w - 70, y + 24, 8, 28, 0xFFFFFF); fillRect(x + w - 54, y + 24, 8, 28, 0xFFFFFF); } else fillTri(x + w - 68, y + 22, x + w - 68, y + 54, x + w - 42, y + 38, 0xFFFFFF);
    int dur = q.durMs ? q.durMs : 1; fillRect(x + 20, y + h - 6, w - 40, 3, 0xFFFFFF, 50); fillRect(x + 20, y + h - 6, (int)((w - 40) * clamp01(posMs() / (float)dur)), 3, ACC);
    (void)t;
}
static void drawSplash(double t, bool ready) {
    memcpy(bb, bgDefault, (size_t)W * H * 4);
    float env = easeOut((float)((t - 0.5) / 1.4)); const int nb = 36, bw = 22, gp = 12; int x0 = (W - (nb * (bw + gp) - gp)) / 2;
    for (int i = 0; i < nb; i++) { float a = 0.5f + 0.5f * sinf((float)t * 3.1f + i * 0.47f), b2 = 0.5f + 0.5f * sinf((float)t * 1.7f - i * 0.31f); int hgt = 14 + (int)(150 * env * (0.25f + 0.75f * a * b2)); float k = i / (float)(nb - 1);
        u32 col = ((u32)(110 + 90 * k) << 16) | ((u32)(150 - 40 * k) << 8) | 255; fillRound(x0 + i * (bw + gp), 700 - hgt, bw, hgt * 2, bw / 2, col, (int)(200 * env)); }
    const char *title = "Wave"; int nch = t < 1.0 ? 0 : (int)((t - 1.0) / 0.22) + 1; if (nch > 4) nch = 4; char tb[8]; memcpy(tb, title, nch); tb[nch] = 0;
    int tw = textW(title, 150, 1); if (nch) drawText(tb, (W - tw) / 2, 180, 150, 1, 0xFFFFFF, 255);
    int sa = (int)(clamp01((float)((t - 2.6) / 0.8)) * 255); drawTextC("music player for PlayStation 4", W / 2, 360, 34, 0, 0xB8C4E8, sa);
    int ba = (int)(clamp01((float)((t - 1.5) / 0.6)) * 255); static float prog = 0; float target = clamp01((float)((t - 1.8) / 4.5)); if (!ready && target > 0.9f) target = 0.9f; prog += (target - prog) * 0.08f;
    fillRound((W - 700) / 2, 880, 700, 10, 5, 0xFFFFFF, ba / 5); fillRound((W - 700) / 2, 880, (int)(700 * prog), 10, 5, ACC, ba);
    const char *st = t < 3.0 ? "Warming up..." : t < 4.4 ? "Tuning the sound..." : t < 5.6 ? "Connecting..." : ready ? "Ready" : "Loading your library..."; drawTextC(st, W / 2, 910, 24, 0, 0x99A3C4, ba);
    if (t > 2.0) drawTextC("Press X to skip", W / 2, 1030, 20, 0, 0xFFFFFF, (int)(40 + 30 * sinf((float)t * 3)));
}
static void drawField(int x, int y, int w, const char *label, const char *text, bool focus, bool mask) {
    drawText(label, x + 6, y - 34, 24, 0, 0xA9B4D6); fillRound(x - 3, y - 3, w + 6, 78, 22, focus ? ACC : 0xFFFFFF, focus ? 255 : 40); fillRound(x, y, w, 72, 20, 0x0B0E1A, 255);
    char b[120]; if (mask) { int n = strlen(text); if (n > 40) n = 40; for (int i = 0; i < n; i++) memcpy(b + i * 3, "\xE2\x80\xA2", 3); b[n * 3] = 0; } else strncpy(b, text, 119), b[119] = 0;
    drawTextFit(b, x + 24, y + 18, 32, 0, w - 48, 0xFFFFFF);
}
static void drawBtnR(const char *label, int x, int y, int w, int h, bool focus) { fillRound(x, y, w, h, h / 2, focus ? ACC : 0xFFFFFF, focus ? 255 : 36); drawTextC(label, x + w / 2, y + h / 2 - 20, 34, 1, focus ? 0x0B0E1A : 0xFFFFFF); }
enum { K_TYPE, K_ADDR, K_KEY, K_USER, K_PASS, K_CONNECT };
static int setupKind(int idx) { static const int j[5] = {K_TYPE, K_ADDR, K_USER, K_PASS, K_CONNECT}, m[6] = {K_TYPE, K_ADDR, K_KEY, K_USER, K_PASS, K_CONNECT}; return backend ? m[idx] : j[idx]; }
static int setupCount() { return backend ? 6 : 5; }
static void drawSetup(double t) {
    drawBg(); fillRound(380, 40, 1160, 1000, 40, 0xFFFFFF, 14); drawTextC("Connect your music", W / 2, 62, 50, 1, 0xFFFFFF);
    const char *names[2] = {"Jellyfin", "Mornye / Subsonic"}; bool tf = setupFocus == 0;
    for (int i = 0; i < 2; i++) { int x = W / 2 - 390 + i * 400, act = backend == i; if (tf) fillRound(x - 3, 143, 386, 70, 35, ACC, act ? 255 : 120); fillRound(x, 146, 380, 64, 32, act ? ACC : 0xFFFFFF, act ? 255 : 30); drawTextC(names[i], x + 190, 160, 30, 1, act ? 0x0B0E1A : 0xFFFFFF); }
    if (backend) { drawTextC("In Mornye on your computer:  Settings > Mornye on your phone > Add another Subsonic app", W / 2, 226, 20, 0, 0xA9B4D6); drawTextC("Type the address and API key it shows (leave the key empty to use a username and password instead)", W / 2, 254, 20, 0, 0xA9B4D6); }
    else drawTextC("Your Jellyfin server address, username and password", W / 2, 232, 22, 0, 0xA9B4D6);
    int n = setupCount(), y = 330;
    for (int i = 1; i < n; i++) {
        int k = setupKind(i); bool f = setupFocus == i;
        if (k == K_ADDR) { drawField(480, y, 960, backend ? "Address  (e.g. 192.168.1.20:47710)" : "Address  (e.g. 192.168.1.20:8096 or https://music.example.com)", edUrl, f, false); y += 118; }
        else if (k == K_KEY) { drawField(480, y, 960, "API key", edKey, f, false); y += 118; }
        else if (k == K_USER) { drawField(480, y, 960, backend ? "Username  (only if you have no API key)" : "Username", edUser, f, false); y += 118; }
        else if (k == K_PASS) { drawField(480, y, 960, backend ? "Password  (only if you have no API key)" : "Password", edPass, f, true); y += 118; }
        else { drawBtnR(connecting ? "Connecting..." : "Connect", 760, y + 6, 400, 84, f); y += 110; }
    }
    if (albState == 3 && netErr[0] && !connecting) drawTextC(netErr, W / 2, y + 8, 26, 0, 0xFF7A7A);
    drawTextC("Up/Down  Move      Left/Right  Server type      X  Select      O  Back", W / 2, 1050, 20, 0, 0xFFFFFF, 110); drawToast(t);
}
static void drawLib(double t, double tm) {
    drawBg(); drawText("Library", 180, 54, 54, 1, 0xFFFFFF); char sub[80]; snprintf(sub, sizeof sub, albState == 2 ? "%d albums" : albState == 1 ? "Loading..." : "", nalb); drawText(sub, 180 + textW("Library", 54, 1) + 28, 80, 26, 0, 0xA9B4D6);
    { char sv[260]; snprintf(sv, sizeof sv, "%s  -  %s", backend ? "Mornye / Subsonic" : "Jellyfin", srvUrl); drawTextR(sv, W - 120, 74, 22, 0, 0xFFFFFF, 90); }
    const int cols = 5, tile = 268, gx = 56, pitch = 388, x0 = (W - (cols * tile + (cols - 1) * gx)) / 2, y0 = 170;
    int rows = (nalb + cols - 1) / cols; float tgt = (libSel / cols) * pitch - 20; float maxS = rows * pitch - 700; if (maxS < 0) maxS = 0; if (tgt > maxS) tgt = maxS; if (tgt < 0) tgt = 0; libScroll += (tgt - libScroll) * 0.2f;
    cy0 = 130; cy1 = qPos >= 0 ? 960 : 1060;
    if (albState == 2 && nalb == 0) drawTextC("No albums found in this library", W / 2, 480, 34, 0, 0xA9B4D6);
    for (int i = 0; i < nalb; i++) {
        int r = i / cols, c = i % cols; int x = x0 + c * (tile + gx), y = y0 + r * pitch - (int)libScroll; if (y > cy1 || y + pitch < cy0) continue;
        float p = easeOut((float)((tm - 0.1 - c * 0.06 - (r < 3 ? r * 0.08 : 0.2)) / 0.4)); if (p <= 0) continue; int al = (int)(p * 255); y += (int)((1 - p) * 40);
        bool sel = i == libSel; int sz = sel ? 288 : tile, ox = sel ? -10 : 0;
        if (sel) fillRound(x + ox - 6, y + ox - 6, sz + 12, sz + 12, 30, ACC, 255);
        Cov *cv = (albums[i].hasCover && albums[i].cover[0]) ? covGet(albums[i].cover, 300) : 0;
        if (cv && cv->state == 2) { blit(cv->im, x + ox, y + ox, sz, sz, al); } else { fillRound(x + ox, y + ox, sz, sz, 22, 0xFFFFFF, 28 * al / 255); char l[2] = {albums[i].name[0], 0}; drawTextC(l, x + tile / 2, y + 90, 90, 1, 0xFFFFFF, 90 * al / 255); }
        drawTextFit(albums[i].name, x, y + tile + 22, 26, 1, tile, 0xFFFFFF, al); drawTextFit(albums[i].artist, x, y + tile + 56, 22, 0, tile, 0xA9B4D6, al);
    }
    cy0 = 0; cy1 = H; drawMini(t);
    drawTextC("X Open     Square Shuffle all     Triangle Now playing     Options Server     L1/R1 Prev/Next", W / 2, qPos >= 0 ? 1066 : 1034, 20, 0, 0xFFFFFF, 90); drawToast(t);
}
static void drawTracks(double t, double tm) {
    drawBg(); fillRound(120, 120, 560, 830, 36, 0x000000, 70); Cov *cv = covGet(tAlbumCover, 400);
    if (cv && cv->state == 2) blit(cv->im, 160, 160, 480, 480); else fillRound(160, 160, 480, 480, 28, 0xFFFFFF, 28);
    int ai = -1; for (int i = 0; i < nalb; i++) if (!strcmp(albums[i].id, tAlbumId)) ai = i;
    if (ai >= 0) { drawTextFit(albums[ai].name, 160, 670, 36, 1, 480, 0xFFFFFF); drawTextFit(albums[ai].artist, 160, 722, 26, 0, 480, 0xA9B4D6); char y[32]; snprintf(y, sizeof y, "%d  -  %d tracks", albums[ai].year, (int)nT); drawText(y, 160, 764, 22, 0, 0xFFFFFF, 130); }
    cy0 = 110; cy1 = qPos >= 0 ? 960 : 1040; const int rh = 78; float tgt = trSel * rh - 300; float maxS = nT * rh - 780; if (maxS < 0) maxS = 0; if (tgt > maxS) tgt = maxS; if (tgt < 0) tgt = 0; trScroll += (tgt - trScroll) * 0.2f;
    if (tState == 1) drawText("Loading tracks...", 800, 400, 32, 0, 0xA9B4D6); else if (tState == 3) drawText("Couldn't load tracks", 800, 400, 32, 0, 0xFF7A7A);
    for (int i = 0; i < nT; i++) {
        int y = 130 + i * rh - (int)trScroll; if (y > cy1 || y + rh < cy0) continue; float p = easeOut((float)((tm - i * 0.03) / 0.35)); if (p <= 0) continue; int al = (int)(p * 255); int x = 760 + (int)((1 - p) * 60);
        bool sel = i == trSel, now = qPos >= 0 && !strcmp(Q[qPos].id, T[i].id); if (sel) fillRound(x - 20, y, 1030, rh - 8, 24, ACC, 70 * al / 255);
        char n[16]; snprintf(n, sizeof n, "%d", T[i].num ? T[i].num : i + 1); if (now) fillTri(x + 8, y + 22, x + 8, y + 46, x + 28, y + 34, ACC, al); else drawTextR(n, x + 40, y + 20, 26, 0, 0xFFFFFF, 120 * al / 255);
        drawTextFit(T[i].title, x + 70, y + 8, 30, now ? 1 : 0, 700, now ? ACC : 0xFFFFFF, al); drawTextFit(T[i].artist, x + 70, y + 40, 20, 0, 700, 0xA9B4D6, al * 200 / 255);
        char d[16]; fmtTime(T[i].durMs, d); drawTextR(d, x + 960, y + 22, 24, 0, 0xFFFFFF, 130 * al / 255);
    }
    cy0 = 0; cy1 = H; drawMini(t); drawTextC("X Play     Square Shuffle album     O Back     Triangle Now playing", W / 2, qPos >= 0 ? 1066 : 1034, 20, 0, 0xFFFFFF, 90); drawToast(t);
}
static void drawWords(Lyrics &L, int w0, int wn, int x, int y, int rowH, int px, int font, bool active, int lp, int baseAlpha, float af) {
    for (int k = 0; k < wn; k++) {
        LWord &w = L.words[w0 + k]; int wx = x + w.x, wy = y + w.row * rowH;
        if (active) {
            int full = (int)(255 * af), dim = (int)(105 * af);
            if (lp >= w.e) drawText(w.t, wx, wy, px, font, 0xFFFFFF, full);
            else if (lp <= w.s) drawText(w.t, wx, wy, px, font, 0xFFFFFF, dim);
            else { drawText(w.t, wx, wy, px, font, 0xFFFFFF, dim); int sx1 = cx1; cx1 = wx + (int)(w.w * clamp01((lp - w.s) / (float)(w.e - w.s))); drawText(w.t, wx, wy, px, font, 0xFFFFFF, full); cx1 = sx1; }
        } else drawText(w.t, wx, wy, px, font, 0xFFFFFF, (int)(baseAlpha * af));
    }
}
static void drawLyrics(double t, double dt, int pos, int dur) {
    const int lx = 1000, anchor = 400; cy0 = 70; cy1 = 1010;
    if (lyStatus == 1) { char l[32]; snprintf(l, sizeof l, "Loading lyrics%.*s", (int)(t * 3) % 4, "..."); drawText(l, lx, anchor, 40, 1, 0xFFFFFF, 130); }
    else if (lyStatus == 3 || !LY[lyAct].nLines) drawText("No lyrics found for this song", lx, anchor, 38, 1, 0xFFFFFF, 110);
    else {
        Lyrics &L = LY[lyAct]; int mode = trMode; if (mode == 1 && !L.hasTr) mode = 0; if (mode == 2 && !L.hasRo) mode = 0; if (!L.laid || L.laidMode != mode) layoutLyrics(L, mode);
        bool synced = lyStatus == 2; int lp = pos + 180, cur = -1; if (synced) { for (int i = 0; i < L.nLines; i++) if (L.lines[i].s <= lp) cur = i; }
        float target = synced ? (cur >= 0 ? (float)L.lines[cur].y : -120.f) : clamp01(pos / (float)(dur ? dur : 1)) * fmaxf(0.f, (float)L.totalH - 500); lyScroll += (target - lyScroll) * fminf(1.f, (float)dt * 6.5f);
        for (int i = 0; i < L.nLines; i++) {
            LLine &ln = L.lines[i]; int sy = anchor + ln.y - (int)lyScroll; if (sy > 1010 || sy + ln.h < 70) continue; int dist = cur < 0 ? 1 : abs(i - cur); int base = !synced ? 215 : (i == cur ? 255 : (150 - dist * 34 < 38 ? 38 : 150 - dist * 34)); bool act = synced && i == cur;
            drawWords(L, ln.w0, ln.wn, lx, sy, 56, 42, 1, act, lp, base, 1.f); int y2 = sy + ln.rowsM * 56;
            if (ln.rowsB) { drawWords(L, ln.b0, ln.bn, lx, y2 + 2, 42, 30, 0, act, lp, base, 0.75f); y2 += ln.rowsB * 42 + 4; }
            if (ln.rowsT) { drawWords(L, ln.t0, ln.tn, lx, y2 + 2, 38, 28, 0, false, lp, base, 0.8f); y2 += ln.rowsT * 38 + 4; }
            if (ln.rowsR) drawWords(L, ln.r0, ln.rn, lx, y2 + 2, 36, 26, 0, false, lp, base, 0.8f);
        }
    }
    cy0 = 0; cy1 = H;
}
static void drawNow(double t, double dt) {
    drawBg(); fillRect(0, 0, W, H, 0x000000, 35); if (qPos < 0) { drawTextC("Nothing playing", W / 2, 480, 40, 0, 0xFFFFFF, 160); return; }
    QTrack &q = Q[qPos]; int dur = q.durMs ? q.durMs : 1, pos = posMs(); if (pos > dur) pos = dur;
    Cov *cv = covGet(curCoverId, 560); fillRound(214, 150, 560, 560, 30, 0x000000, 90);
    if (cv && cv->state == 2) blit(cv->im, 200, 130, 560, 560); else fillRound(200, 130, 560, 560, 30, 0xFFFFFF, 26);
    drawTextFit(q.title, 200, 722, 40, 1, 560, 0xFFFFFF); drawTextFit(q.artist, 200, 778, 28, 0, 560, 0xD0D6EC); drawTextFit(q.album, 200, 818, 24, 0, 560, 0xFFFFFF, 130);
    fillRound(200, 878, 560, 8, 4, 0xFFFFFF, 60); int pw = (int)(560 * clamp01(pos / (float)dur)); fillRound(200, 878, pw > 8 ? pw : 8, 8, 4, 0xFFFFFF, 255); fillCircle(200 + pw, 882, 9, 0xFFFFFF);
    char a[16], b[16]; fmtTime(pos, a); fmtTime(dur - pos, b); char nb[24]; snprintf(nb, sizeof nb, "-%s", b); drawText(a, 200, 898, 22, 0, 0xFFFFFF, 150); drawTextR(nb, 760, 898, 22, 0, 0xFFFFFF, 150);
    if (fmtHz > 0) { char f[80]; if (fmtKbps > 0) snprintf(f, sizeof f, "%s  \xC2\xB7  %.1f kHz  \xC2\xB7  %d kbps", fmtName(), fmtHz / 1000.0, fmtKbps); else snprintf(f, sizeof f, "%s  \xC2\xB7  %.1f kHz", fmtName(), fmtHz / 1000.0); drawTextC(f, 480, 898, 20, 0, 0xFFFFFF, 120); }
    if (fmtId != F_MP3 && !fileDone && !streamErr) { char d[48]; if (dlTotal > 0) snprintf(d, sizeof d, "Downloading %d%%", (int)(fileLen * 100 / dlTotal)); else snprintf(d, sizeof d, "Downloading %d MB", (int)(fileLen >> 20)); drawTextC(d, 480, 930, 22, 0, ACC, 230); }
    else if (!paused && pcmAvail() == 0 && !streamErr) drawTextC("Buffering...", 480, 930, 22, 0, ACC, 230);
    int cy = 984, cx = 480; drawTextC("\xE2\x87\x84", cx - 230, cy - 24, 40, 0, shuffleOn ? ACC : 0xFFFFFF, shuffleOn ? 255 : 120);
    fillRect(cx - 132, cy - 16, 5, 32, 0xFFFFFF); fillTri(cx - 98, cy - 16, cx - 98, cy + 16, cx - 126, cy, 0xFFFFFF); fillRect(cx + 127, cy - 16, 5, 32, 0xFFFFFF); fillTri(cx + 98, cy - 16, cx + 98, cy + 16, cx + 126, cy, 0xFFFFFF);
    fillCircle(cx, cy, 38, 0xFFFFFF); if (paused) fillTri(cx - 11, cy - 17, cx - 11, cy + 17, cx + 19, cy, 0x0B0E1A); else { fillRect(cx - 14, cy - 17, 9, 34, 0x0B0E1A); fillRect(cx + 5, cy - 17, 9, 34, 0x0B0E1A); }
    drawTextC(repeatMode == 2 ? "\xE2\x86\xBB 1" : "\xE2\x86\xBB", cx + 230, cy - 24, 40, 0, repeatMode ? ACC : 0xFFFFFF, repeatMode ? 255 : 120);
    if (t - volShow < 2.0) { int al = (int)(255 * clamp01((float)(2.0 - (t - volShow)))); fillRound(W - 480, 40, 380, 60, 30, 0x000000, 120 * al / 255); fillRound(W - 440, 66, 240, 8, 4, 0xFFFFFF, 70 * al / 255); fillRound(W - 440, 66, (int)(240 * volume) + 8, 8, 4, 0xFFFFFF, al); char v[16]; snprintf(v, sizeof v, "%d%%", (int)(volume * 100 + 0.5f)); drawTextR(v, W - 120, 58, 24, 0, 0xFFFFFF, al); }
    drawLyrics(t, dt, pos, dur);
    drawTextC("X Pause   L1/R1 Prev/Next   Left/Right Seek   Up/Down Volume   Square Shuffle   Triangle Repeat   L2 Translation   O Back", W / 2, 1050, 18, 0, 0xFFFFFF, 80); drawToast(t);
}
static void drawCurrent(double t, double dt, double tm) {
    if (screen == S_SETUP) drawSetup(t); else if (screen == S_LIB) drawLib(t, tm); else if (screen == S_TRACKS) drawTracks(t, tm); else drawNow(t, dt);
}
static bool imeText(const char *title, char *buf, int maxLen, bool password) {
    static uint16_t tb[132], tt[64], ph[2]; memset(tb, 0, sizeof tb); memset(tt, 0, sizeof tt); ph[0] = ph[1] = 0;
    { int i = 0; for (; buf[i] && i < maxLen; i++) tb[i] = (u8)buf[i]; tb[i] = 0; } { int i = 0; for (; title[i] && i < 60; i++) tt[i] = (u8)title[i]; tt[i] = 0; }
    OrbisImeDialogSetting p; memset(&p, 0, sizeof p); p.userId = g_uid; p.type = ORBIS_TYPE_DEFAULT; p.supportedLanguages = 0; p.enterLabel = ORBIS_BUTTON_LABEL_DEFAULT; p.inputMethod = ORBIS__DEFAULT;
    p.filter = NULL; p.option = password ? 4 : 0; p.maxTextLength = maxLen; p.inputTextBuffer = (wchar_t *)tb; p.posx = W / 2.f; p.posy = H / 2.f; p.horizontalAlignment = ORBIS_H_CENTER; p.verticalAlignment = ORBIS_V_CENTER; p.placeholder = (const wchar_t *)ph; p.title = (const wchar_t *)tt;
    if (sceImeDialogInit(&p, NULL) < 0) { toast("Keyboard not available"); return false; }
    for (int frames = 0;; frames++) { OrbisDialogStatus st = sceImeDialogGetStatus(); if (st == ORBIS_DIALOG_STATUS_STOPPED || (st == ORBIS_DIALOG_STATUS_NONE && frames > 30)) break; double t = nowS() - g_t0; drawCurrent(t, 0.016, 10); present(); }
    OrbisDialogResult r; memset(&r, 0, sizeof r); sceImeDialogGetResult(&r); sceImeDialogTerm(); if (r.endstatus != ORBIS_DIALOG_OK) return false;
    int n = 0; for (; tb[n] && n < maxLen; n++) buf[n] = (tb[n] >= 32 && tb[n] < 127) ? (char)tb[n] : '?'; buf[n] = 0; return true;
}
static void openAlbum(int i) {
    if (i < 0 || i >= nalb) return; strncpy(tAlbumId, albums[i].id, 47); strncpy(tAlbumCover, albums[i].cover, 47); nT = 0; tState = 1; trSel = 0; trScroll = 0; screen = S_TRACKS; Job j; memset(&j, 0, sizeof j); j.type = J_TRACKS; strncpy(j.a, albums[i].id, 71); pushJob(j);
}
static void doConnect() {
    char u[200]; strncpy(u, edUrl, 199); u[199] = 0; int n = strlen(u); while (n > 0 && (u[n - 1] == '/' || u[n - 1] == ' ')) u[--n] = 0; char *st = u; while (*st == ' ') st++;
    if (!*st) { toast("Enter the server address"); return; }
    if (backend == 0 && !edUser[0]) { toast("Enter your username"); return; }
    if (backend == 1 && !edKey[0] && !edUser[0]) { toast("Enter the API key, or a username and password"); return; }
    if (backend == 0 && strncmp(st, "http://", 7) && strncmp(st, "https://", 8)) snprintf(srvUrl, sizeof srvUrl, "http://%s", st); else strncpy(srvUrl, st, 199);
    strncpy(userName, edUser, 63); strncpy(subKey, edKey, 99); int kl = strlen(subKey); while (kl > 0 && subKey[kl - 1] == ' ') subKey[--kl] = 0;
    accessToken[0] = 0; subToken[0] = 0; connecting = true; albState = 1; netErr[0] = 0; Job j; memset(&j, 0, sizeof j); j.type = J_LOGIN; strncpy(j.pw, edPass, 63); pushJob(j);
}
static void streamErrMsg(int c, char *o, int cap) {
    if (c == -1) snprintf(o, cap, "Couldn't reach the server to stream this song"); else if (c == -2) snprintf(o, cap, "Couldn't decode this file"); else if (c == -3) snprintf(o, cap, "AAC/M4A needs ffmpeg on the server (Mornye can convert it to MP3)");
    else if (c == -4) snprintf(o, cap, "The server refused to stream this song"); else if (c == -5) snprintf(o, cap, "Not enough memory for this file"); else snprintf(o, cap, "Couldn't stream this song (%d)", c);
}

int main() {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!videoInit()) for (;;) sceKernelSleep(1);
    bb = (u32 *)malloc((size_t)W * H * 4); bgBlur = (u32 *)malloc((size_t)W * H * 4); bgDefault = (u32 *)malloc((size_t)W * H * 4); bgPrev = (u32 *)malloc((size_t)W * H * 4); sring = (u8 *)malloc(SRING);
    bakeDefaultBg(); memcpy(bgBlur, bgDefault, (size_t)W * H * 4); memcpy(bgPrev, bgDefault, (size_t)W * H * 4); loadFonts(); loadConfig();
    scePadInit(); OrbisUserServiceInitializeParams up; memset(&up, 0, sizeof up); up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST; sceUserServiceInitialize(&up);
    int uid = 0; sceUserServiceGetInitialUser(&uid); g_uid = uid; int pad = scePadOpen(uid, 0, 0, NULL); double padTry = 0;
    sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG); sceCommonDialogInitialize(); bool netOk = httpInit(); audioInit();
    pthread_t th; pthread_create(&th, NULL, workerThread, NULL); pthread_detach(th); pthread_create(&th, NULL, streamThread, NULL); pthread_detach(th); pthread_create(&th, NULL, decodeThread, NULL); pthread_detach(th);
    strncpy(edUrl, srvUrl, 199); strncpy(edUser, userName, 63); strncpy(edKey, subKey, 99);
    if (isAuthed() && srvUrl[0]) { albState = 1; Job j; memset(&j, 0, sizeof j); j.type = J_ALBUMS; pushJob(j); }
    g_t0 = nowS(); double last = 0, tScreen = 0, lastVol = 0; uint32_t prev = 0; bool volDirty = false; double volChange = 0;
    for (;;) {
        double t = nowS() - g_t0, dt = t - last; last = t; if (dt > 0.1) dt = 0.1; g_anim = t;
        if (pad < 0 && t - padTry > 1.0) { padTry = t; pad = scePadOpen(uid, 0, 0, NULL); }
        uint32_t btn = 0; OrbisPadData pd; memset(&pd, 0, sizeof pd); if (pad >= 0) { scePadReadState(pad, &pd); btn = pd.buttons; } uint32_t pr = btn & ~prev; prev = btn;
        if (!netOk && t > 1) { toast("Network failed to start"); netOk = true; }
        if (connecting && albState != 1) { connecting = false; if (albState == 2) { screen = S_LIB; tScreen = t; libSel = 0; toast("Connected"); } else toast(netErr[0] ? netErr : "Login failed"); }
        pthread_mutex_lock(&jm); if (pendingBg) { if (!strcmp(pendingBgFor, curCoverId)) { memcpy(bgPrev, bgBlur, (size_t)W * H * 4); memcpy(bgBlur, pendingBg, (size_t)W * H * 4); bgBlend = 0; } free(pendingBg); pendingBg = 0; } pthread_mutex_unlock(&jm);
        if (bgBlend < 1) { bgBlend += dt / 0.9; if (bgBlend > 1) bgBlend = 1; }
        if (trackEnded) { trackEnded = 0; nextTrack(true); }
        if (streamErr) { char m[120]; streamErrMsg(streamErr, m, sizeof m); toast(m); streamErr = 0; paused = 1; }
        if (!splashDone) {
            bool ready = !isAuthed() || albState == 2 || albState == 3; if (splashEnd < 0 && ((t > 6.8 && ready) || t > 12.0)) splashEnd = t; if (splashEnd < 0 && t > 2.0 && (pr & ORBIS_PAD_BUTTON_CROSS)) splashEnd = t;
            drawSplash(t, ready);
            if (splashEnd >= 0) { float f = clamp01((float)((t - splashEnd) / 0.5)); fillRect(0, 0, W, H, 0x000000, (int)(f * 255)); if (f >= 1) { splashDone = true; tScreen = t; screen = (isAuthed() && albState == 2) ? S_LIB : S_SETUP; } }
            float f0 = 1 - clamp01((float)(t / 0.6)); if (f0 > 0) fillRect(0, 0, W, H, 0x000000, (int)(f0 * 255)); present(); continue;
        }
        double tm = t - tScreen;
        if (tm > 0.25) {
            if (qPos >= 0 && screen != S_SETUP) { if (pr & ORBIS_PAD_BUTTON_R1) nextTrack(false); if (pr & ORBIS_PAD_BUTTON_L1) prevTrack(); }
            if (screen == S_SETUP) {
                int cnt = setupCount(), kind = setupKind(setupFocus); if (setupFocus >= cnt) setupFocus = cnt - 1;
                if ((pr & ORBIS_PAD_BUTTON_DOWN) && setupFocus < cnt - 1) setupFocus++; if ((pr & ORBIS_PAD_BUTTON_UP) && setupFocus > 0) setupFocus--;
                if (kind == K_TYPE && (pr & (ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_CROSS))) { backend ^= 1; netErr[0] = 0; if (albState == 3) albState = 0; }
                if ((pr & ORBIS_PAD_BUTTON_CIRCLE) && albState == 2 && isAuthed()) { screen = S_LIB; tScreen = t; }
                if ((pr & ORBIS_PAD_BUTTON_CROSS) && kind != K_TYPE) {
                    if (kind == K_ADDR) { imeText("Server address", edUrl, 150, false); prev = 0; } else if (kind == K_KEY) { imeText("API key", edKey, 90, false); prev = 0; }
                    else if (kind == K_USER) { imeText("Username", edUser, 60, false); prev = 0; } else if (kind == K_PASS) { imeText("Password", edPass, 60, true); prev = 0; } else if (!connecting) doConnect();
                }
            } else if (screen == S_LIB) {
                int cols = 5; if ((pr & ORBIS_PAD_BUTTON_RIGHT) && libSel < nalb - 1) libSel++; if ((pr & ORBIS_PAD_BUTTON_LEFT) && libSel > 0) libSel--;
                if ((pr & ORBIS_PAD_BUTTON_DOWN) && libSel + cols < nalb) libSel += cols; else if ((pr & ORBIS_PAD_BUTTON_DOWN) && libSel / cols < (nalb - 1) / cols) libSel = nalb - 1;
                if ((pr & ORBIS_PAD_BUTTON_UP) && libSel >= cols) libSel -= cols;
                if ((pr & ORBIS_PAD_BUTTON_CROSS) && nalb) { openAlbum(libSel); tScreen = t; }
                if (pr & ORBIS_PAD_BUTTON_SQUARE) { Job j; memset(&j, 0, sizeof j); j.type = J_SHUFFLEALL; pushJob(j); toast("Shuffling your songs..."); }
                if ((pr & ORBIS_PAD_BUTTON_TRIANGLE) && qPos >= 0) { prevScreen = S_LIB; screen = S_NOW; tScreen = t; }
                if (pr & ORBIS_PAD_BUTTON_OPTIONS) { screen = S_SETUP; tScreen = t; connecting = false; setupFocus = 0; }
            } else if (screen == S_TRACKS) {
                if ((pr & ORBIS_PAD_BUTTON_DOWN) && trSel < nT - 1) trSel++; if ((pr & ORBIS_PAD_BUTTON_UP) && trSel > 0) trSel--;
                if (pr & ORBIS_PAD_BUTTON_CIRCLE) { screen = S_LIB; tScreen = t; }
                if ((pr & ORBIS_PAD_BUTTON_CROSS) && nT) { shuffleOn = false; startQueueFrom(T, nT, trSel, false); }
                if ((pr & ORBIS_PAD_BUTTON_SQUARE) && nT) startQueueFrom(T, nT, rand() % nT, true);
                if ((pr & ORBIS_PAD_BUTTON_TRIANGLE) && qPos >= 0) { prevScreen = S_TRACKS; screen = S_NOW; tScreen = t; }
            } else {
                if (pr & ORBIS_PAD_BUTTON_CIRCLE) { screen = prevScreen; tScreen = t; }
                if (pr & ORBIS_PAD_BUTTON_CROSS) paused = !paused;
                if (pr & ORBIS_PAD_BUTTON_LEFT) seekBy(-10000); if (pr & ORBIS_PAD_BUTTON_RIGHT) seekBy(10000);
                if (pr & ORBIS_PAD_BUTTON_SQUARE) { toggleShuffle(); toast(shuffleOn ? "Shuffle on" : "Shuffle off"); }
                if (pr & ORBIS_PAD_BUTTON_TRIANGLE) { repeatMode = (repeatMode + 1) % 3; toast(repeatMode == 0 ? "Repeat off" : repeatMode == 1 ? "Repeat all" : "Repeat one"); }
                if (pr & ORBIS_PAD_BUTTON_L2) { Lyrics &L = LY[lyAct]; int nm = (trMode + 1) % 3; if (nm == 1 && !L.hasTr) nm = 2; if (nm == 2 && !L.hasRo) nm = 0; trMode = nm; toast(nm == 0 ? "Original lyrics only" : nm == 1 ? "Showing translation" : "Showing romanization"); }
                if (((btn & ORBIS_PAD_BUTTON_UP) || (btn & ORBIS_PAD_BUTTON_DOWN)) && t - lastVol > 0.07) { lastVol = t; float v = volume + ((btn & ORBIS_PAD_BUTTON_UP) ? 0.02f : -0.02f); volume = v < 0 ? 0 : v > 1 ? 1 : v; volShow = t; volDirty = true; volChange = t; }
            }
        }
        if (volDirty && t - volChange > 1.0) { volDirty = false; saveConfig(); }
        drawCurrent(t, dt, tm);
        float f = 1 - clamp01((float)(tm / 0.35)); if (f > 0 && screen != S_NOW) fillRect(0, 0, W, H, 0x000000, (int)(f * 140));
        present();
    }
    return 0;
}
