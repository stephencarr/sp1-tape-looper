#ifndef FH_PANEL_H
#define FH_PANEL_H
#include "sampler.h"

enum fh_mode { FH_MIX, FH_HEAD_PAGE, FH_FX_PAGE };
typedef struct {
    enum fh_mode mode;
    unsigned track, page;
    bool playing, fn_used, fn_down, held, picked[4];
    uint8_t last[4];
    int key, pending;
    uint32_t pressed_at, pending_at, fn_at;
} fh_panel;
enum { FH_NO_ACTION, FH_PREVIOUS, FH_NEXT, FH_POWER, FH_DRIVE, FH_DFU };
void fh_panel_init(fh_panel *);
int fh_keys(fh_panel *, fh_patch *, int key, bool fn, uint32_t now);
void fh_faders(fh_panel *, fh_patch *, const uint8_t value[4]);
#endif
