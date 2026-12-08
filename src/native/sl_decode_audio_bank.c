/* Native Win64 .ctl boundary. The ROM's offsets and record sizes remain 32-bit
 * and packed; ALBank/ALSound/ALWaveTable are host objects with 64-bit pointers.
 * We decode once into separate objects and preserve shared graph identity. */
#if defined(_WIN64)

#include <ultra64.h>
#include <PR/libaudio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sl_decode_audio_bank.h"
#include "sl_host_alloc.h"

/* The repository's include/stdlib.h also omits exit. */
extern void exit(int status);

enum { SL_BANK_MAX_NODES = 4096 };
enum SlBankKind { BANK_NODE, INST_NODE, SOUND_NODE, ENV_NODE, KEY_NODE,
                  WAVE_NODE, BOOK_NODE, ADPCM_LOOP_NODE, RAW_LOOP_NODE };
typedef struct {
    u32 offset;
    enum SlBankKind kind;
    void *host;
} SlBankMemo;
typedef struct {
    const u8 *wire;
    size_t size;
    const u8 *sample_table;
    ALHeap *rsp_heap;
    SlBankMemo *memo;
    size_t memo_count;
} SlBankDecode;

static void sl_bank_fail(const char *what, u32 offset)
{
    fprintf(stderr, "sightline native: audio bank %s at wire offset %#x\n",
            what, offset);
    exit(2);
}

static const u8 *sl_bank_bytes(SlBankDecode *d, u32 off, size_t len)
{
    if ((size_t)off > d->size || len > d->size - (size_t)off)
        sl_bank_fail("out of bounds", off);
    return d->wire + off;
}

static u16 sl_bank_be16(const u8 *p)
{
    return (u16)(((u16)p[0] << 8) | p[1]);
}

static u32 sl_bank_be32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

static void *sl_bank_new(size_t bytes)
{
    void *p = calloc(1, bytes);
    if (p == NULL)
        sl_bank_fail("host allocation failed", 0);
    return p;
}

static void *sl_bank_memo(SlBankDecode *d, u32 off, enum SlBankKind kind)
{
    size_t i;
    for (i = 0; i < d->memo_count; ++i)
        if (d->memo[i].offset == off) {
            if (d->memo[i].kind != kind)
                sl_bank_fail("offset reused as a different record kind", off);
            return d->memo[i].host;
        }
    return NULL;
}

static void sl_bank_remember(SlBankDecode *d, u32 off,
                             enum SlBankKind kind, void *host)
{
    if (d->memo_count == SL_BANK_MAX_NODES)
        sl_bank_fail("node index full", off);
    d->memo[d->memo_count++] = (SlBankMemo){off, kind, host};
}

static ALEnvelope *sl_bank_env(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALEnvelope *v;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, ENV_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 14);
    v = sl_bank_new(sizeof(*v));
    sl_bank_remember(d, off, ENV_NODE, v);
    v->attackTime = sl_bank_be32(p);
    v->decayTime = sl_bank_be32(p + 4);
    v->releaseTime = sl_bank_be32(p + 8);
    v->attackVolume = p[12];
    v->decayVolume = p[13];
    return v;
}

static ALKeyMap *sl_bank_key(SlBankDecode *d, u32 off)
{
    ALKeyMap *v;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, KEY_NODE)) != NULL) return v;
    v = sl_bank_new(sizeof(*v));
    memcpy(v, sl_bank_bytes(d, off, 6), 6);
    sl_bank_remember(d, off, KEY_NODE, v);
    return v;
}

static ALADPCMBook *sl_bank_book(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALADPCMBook *v;
    u32 order, predictors;
    size_t words, bytes;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, BOOK_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 8);
    order = sl_bank_be32(p);
    predictors = sl_bank_be32(p + 4);
    if (!order || !predictors || order > (SIZE_MAX / (8u * sizeof(s16))) / predictors)
        sl_bank_fail("invalid ADPCM book dimensions", off);
    words = (size_t)order * predictors * 8u;
    bytes = __builtin_offsetof(ALADPCMBook, book) + words * sizeof(s16);
    p = sl_bank_bytes(d, off, 8 + words * sizeof(s16));
    v = alHeapAlloc(d->rsp_heap, 1, bytes);
    if (v == NULL)
        sl_bank_fail("audio heap exhausted for ADPCM book", off);
    memset(v, 0, bytes);
    sl_bank_remember(d, off, BOOK_NODE, v);
    v->order = order;
    v->npredictors = predictors;
    /* The audio interpreter reads these coefficient bytes in big-endian order. */
    memcpy(v->book, p + 8, words * sizeof(s16));
    return v;
}

static ALADPCMloop *sl_bank_adpcm_loop(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALADPCMloop *v;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, ADPCM_LOOP_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 12 + sizeof(ADPCM_STATE));
    v = sl_bank_new(sizeof(*v));
    sl_bank_remember(d, off, ADPCM_LOOP_NODE, v);
    v->start = sl_bank_be32(p);
    v->end = sl_bank_be32(p + 4);
    v->count = sl_bank_be32(p + 8);
    memcpy(v->state, p + 12, sizeof(ADPCM_STATE));
    return v;
}

static ALRawLoop *sl_bank_raw_loop(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALRawLoop *v;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, RAW_LOOP_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 12);
    v = sl_bank_new(sizeof(*v));
    sl_bank_remember(d, off, RAW_LOOP_NODE, v);
    v->start = sl_bank_be32(p);
    v->end = sl_bank_be32(p + 4);
    v->count = sl_bank_be32(p + 8);
    return v;
}

static ALWaveTable *sl_bank_wave(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALWaveTable *v;
    u32 sample_offset;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, WAVE_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 20);
    sample_offset = sl_bank_be32(p);
    if ((uintptr_t)d->sample_table > UINTPTR_MAX - sample_offset)
        sl_bank_fail("sample address overflow", off);
    v = sl_bank_new(sizeof(*v));
    sl_bank_remember(d, off, WAVE_NODE, v);
    v->base = (u8 *)(d->sample_table + sample_offset);
    v->len = (s32)sl_bank_be32(p + 4);
    v->type = p[8];
    v->flags = 1;
    if (v->type == AL_ADPCM_WAVE) {
        v->waveInfo.adpcmWave.loop = sl_bank_adpcm_loop(d, sl_bank_be32(p + 12));
        v->waveInfo.adpcmWave.book = sl_bank_book(d, sl_bank_be32(p + 16));
    } else if (v->type == AL_RAW16_WAVE) {
        v->waveInfo.rawWave.loop = sl_bank_raw_loop(d, sl_bank_be32(p + 12));
    } else {
        sl_bank_fail("unknown wavetable type", off);
    }
    return v;
}

static ALSound *sl_bank_sound(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALSound *v;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, SOUND_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 16);
    v = sl_bank_new(sizeof(*v));
    sl_bank_remember(d, off, SOUND_NODE, v);
    v->envelope = sl_bank_env(d, sl_bank_be32(p));
    v->keyMap = sl_bank_key(d, sl_bank_be32(p + 4));
    v->wavetable = sl_bank_wave(d, sl_bank_be32(p + 8));
    v->samplePan = p[12];
    v->sampleVolume = p[13];
    v->flags = 1;
    return v;
}

static ALInstrument *sl_bank_instrument(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALInstrument *v;
    size_t i, count, bytes;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, INST_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 16);
    count = sl_bank_be16(p + 14);
    if (count > (d->size - off - 16) / 4)
        sl_bank_fail("instrument sound array out of bounds", off);
    bytes = __builtin_offsetof(ALInstrument, soundArray) + count * sizeof(ALSound *);
    v = sl_bank_new(bytes > sizeof(*v) ? bytes : sizeof(*v));
    sl_bank_remember(d, off, INST_NODE, v);
    memcpy(v, p, 12);
    v->flags = 1;
    v->bendRange = (s16)sl_bank_be16(p + 12);
    v->soundCount = (s16)count;
    for (i = 0; i < count; ++i)
        v->soundArray[i] = sl_bank_sound(d, sl_bank_be32(p + 16 + 4 * i));
    return v;
}

static ALBank *sl_bank_bank(SlBankDecode *d, u32 off)
{
    const u8 *p;
    ALBank *v;
    size_t i, count, bytes;
    if (!off) return NULL;
    if ((v = sl_bank_memo(d, off, BANK_NODE)) != NULL) return v;
    p = sl_bank_bytes(d, off, 12);
    count = sl_bank_be16(p);
    if (count > (d->size - off - 12) / 4)
        sl_bank_fail("bank instrument array out of bounds", off);
    bytes = __builtin_offsetof(ALBank, instArray) + count * sizeof(ALInstrument *);
    v = sl_bank_new(bytes > sizeof(*v) ? bytes : sizeof(*v));
    sl_bank_remember(d, off, BANK_NODE, v);
    v->instCount = (s16)count;
    v->flags = 1;
    v->sampleRate = (s32)sl_bank_be32(p + 4);
    v->percussion = sl_bank_instrument(d, sl_bank_be32(p + 8));
    for (i = 0; i < count; ++i)
        v->instArray[i] = sl_bank_instrument(d, sl_bank_be32(p + 12 + 4 * i));
    return v;
}

ALBankFile *sl_decode_audio_bank(const void *wire, size_t wire_size,
                                 const u8 *sample_table, ALHeap *rsp_heap)
{
    SlBankDecode d = {0};
    ALBankFile *out;
    const u8 *p = wire;
    size_t i, count, bytes;
    if (wire == NULL || sample_table == NULL || rsp_heap == NULL || wire_size < 4)
        sl_bank_fail("missing wire data", 0);
    count = sl_bank_be16(p + 2);
    if (sl_bank_be16(p) != AL_BANK_VERSION || count == 0 ||
        count > (wire_size - 4) / 4)
        sl_bank_fail("invalid header", 0);
    d.wire = p;
    d.size = wire_size;
    d.sample_table = sample_table;
    d.rsp_heap = rsp_heap;
    d.memo = sl_bank_new(SL_BANK_MAX_NODES * sizeof(*d.memo));
    bytes = __builtin_offsetof(ALBankFile, bankArray) + count * sizeof(ALBank *);
    out = sl_bank_new(bytes > sizeof(*out) ? bytes : sizeof(*out));
    out->revision = AL_BANK_VERSION;
    out->bankCount = (s16)count;
    for (i = 0; i < count; ++i)
        out->bankArray[i] = sl_bank_bank(&d, sl_bank_be32(p + 4 + 4 * i));
    free(d.memo);
    return out;
}
#endif
