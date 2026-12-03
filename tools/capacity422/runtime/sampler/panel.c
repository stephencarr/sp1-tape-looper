#include "panel.h"
#include <stdlib.h>
#include <string.h>

void fh_panel_init(fh_panel *u)
{
    *u=(fh_panel){.key=-1,.pending=-1};
}

static void page(fh_panel *u,enum fh_mode mode,unsigned track,unsigned slot)
{
    u->mode=mode; u->track=track; u->page=slot;
    memset(u->picked,0,sizeof(u->picked));
    u->pending=-1;
}

/* Stable ladder keys 0..3 = tracks, 4 = play, 5 = T2+3, 6 = T1+4. */
int fh_keys(fh_panel *u,fh_patch *p,int key,bool fn,uint32_t now)
{
    if (fn && !u->fn_down) { u->fn_used=false; u->fn_at=now; }
    if (!fn && u->fn_down && !u->fn_used) page(u,FH_MIX,u->track,0);
    u->fn_down=fn;
    if (fn && !u->fn_used && key<0 && now-u->fn_at>=2200) {
        u->fn_used=true;
        return FH_POWER;
    }
    bool second=u->mode==FH_MIX && key==u->pending && key>=0 && !fn && now-u->pending_at<300;
    if (u->pending>=0 && now-u->pending_at>=300 && !second) {
        p->track[u->pending].muted^=1; u->pending=-1;
    }
    if (key!=u->key) {
        int old=u->key;
        if (old>=0 && old<4 && key<0 && !u->held && !u->fn_used && u->mode==FH_MIX) {
            if (u->pending>=0) p->track[u->pending].muted^=1;
            u->pending=old; u->pending_at=now;
        }
        u->key=key; u->held=false; u->pressed_at=now;
        if (!fn && key>=0) u->fn_used=false;
        if (key==4) { u->playing=!u->playing; u->pending=-1; }
        if (key>=0 && key<4) {
            if (fn) { page(u,FH_FX_PAGE,key,0); u->fn_used=true; u->held=true; }
            else if (second) { page(u,FH_HEAD_PAGE,key,0); u->held=true; }
            else if (u->mode!=FH_MIX) page(u,u->mode,u->track,key);
        }
    }
    if (u->held || key<0) return FH_NO_ACTION;
    if (key<4 && u->mode==FH_HEAD_PAGE && now-u->pressed_at>=550) {
        p->track[u->track].head[key].enabled^=1; u->held=true;
    }
    if (key>=5 && now-u->pressed_at>=3000) {
        u->held=true;
        if (key==6) return FH_DFU;
        if (!u->playing) return FH_DRIVE;
    }
    return FH_NO_ACTION;
}

void fh_faders(fh_panel *u,fh_patch *p,const uint8_t value[4])
{
    for(unsigned i=0;i<4;i++){
        fh_track *t=&p->track[u->track];
        uint8_t *target=u->mode==FH_MIX ? &p->track[i].level :
                        u->mode==FH_HEAD_PAGE ? &t->head[u->page].param[i] : &t->fx[u->page].param[i];
        int delta=(int)value[i]-*target, prev=(int)u->last[i]-*target;
        if (abs(delta)<=3 || (value[i]!=u->last[i] && ((delta<0)!=(prev<0)))) u->picked[i]=true;
        /* Preserve the noise deadband in mid-travel. Both physical end stops
         * must still reach the exact parameter limit from one step away. */
        if (u->picked[i] && (abs(delta)>=2 || value[i]==0 || value[i]==255))
            *target=value[i];
        u->last[i]=value[i];
    }
}
