#ifndef SP1_FOUR_HEAD_SAMPLER_H
#define SP1_FOUR_HEAD_SAMPLER_H
#include <stdbool.h>
#include <stdint.h>

enum { FH_TRACKS = 4, FH_HEADS = 4, FH_SLOTS = 4, FH_RATE = 24000, FH_BLOCK = 128 };
enum fh_effect { FH_EMPTY, FH_FILTER, FH_ECHO, FH_REVERB, FH_WOBBLE };
typedef struct { uint8_t enabled, param[4]; } fh_head;
typedef struct { uint8_t kind, param[4]; } fh_slot;
typedef struct {
    fh_head head[FH_HEADS];
    fh_slot fx[FH_SLOTS];
    uint8_t level, muted;
} fh_track;
typedef struct { fh_track track[FH_TRACKS]; uint8_t volume; } fh_patch;
typedef struct { uint32_t first, frames, blocks, id; uint16_t spb; } fh_clip;
typedef struct { int16_t l, r; } fh_frame;
typedef fh_frame (*fh_reader)(const fh_clip *, unsigned voice, uint32_t frame);
typedef struct { int64_t phase; uint32_t rng, scatter, next_scatter; bool active; } fh_cursor;
typedef struct {
    int16_t ring[2048];
    int32_t low[2], band[2];
    uint32_t clock, wow, flutter;
    uint8_t kind;
} fh_fx_memory;
typedef struct {
    fh_cursor voice[4][4];
    fh_fx_memory fx[4][4];
    fh_clip previous[4];
    int32_t motor_q16;
    fh_frame mix[FH_BLOCK];
} fh_engine;
void fh_defaults(fh_patch *);
bool fh_assign(fh_patch *, unsigned track, unsigned slot, unsigned kind);
int32_t fh_speed(uint8_t value);
void fh_render(fh_engine *, const fh_patch *, const fh_clip clips[4], fh_reader,
               bool playing, fh_frame output[FH_BLOCK]);
#endif
