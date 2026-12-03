#include "sampler.h"
#include <string.h>

static int16_t sat(int32_t x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : x; }
static int32_t blend(int32_t a, int32_t b, int q) { return a + ((b-a)*q >> 8); }

bool fh_assign(fh_patch *p, unsigned t, unsigned s, unsigned kind)
{
    static const uint8_t defaults[][4] = {
        {0}, {192, 40, 20, 128}, {160, 120, 90, 96},
        {160, 140, 100, 100}, {60, 48, 100, 20}
    };
    if (t >= 4 || s >= 4 || kind > FH_WOBBLE) return false;
    fh_slot *slot = &p->track[t].fx[s];
    if (slot->kind != kind) {
        slot->kind = kind;
        memcpy(slot->param, defaults[kind], 4);
    }
    return true;
}

void fh_defaults(fh_patch *p)
{
    memset(p, 0, sizeof(*p));
    p->volume=10;
    for (unsigned t=0; t<4; t++) {
        p->track[t].level = 192;
        for (unsigned h=0; h<4; h++)
            p->track[t].head[h] = (fh_head){h == 0, {0,255,128,0}};
    }
}

int32_t fh_speed(uint8_t x)
{
    if (x < 62) return ((int)x-62)*131072/62;
    if (x <= 66) return 0;
    if (x < 125) return (x-66)*65536/59;
    if (x <= 131) return 65536;
    return 65536 + (x-131)*65536/124;
}

static uint32_t scatter_offset(fh_cursor *c,unsigned voice,uint32_t limit)
{
    c->rng=c->rng*1664525u+1013904223u+voice;
    return (uint64_t)(c->rng>>16)*limit>>16;
}

static void head_block(fh_cursor *c, const fh_head *h, const fh_clip *clip,
                       unsigned voice, fh_reader read, int32_t motor_q16, int32_t sum[][2])
{
    if (!h->enabled || !clip->frames) { c->active=false; return; }
    uint32_t total=clip->frames;
    uint32_t base=(uint64_t)(total-1)*h->param[0]/255;
    uint32_t available=total-base;
    uint32_t minimum=available < 48 ? available : 48;
    uint32_t length=minimum+(uint64_t)(available-minimum)*h->param[1]/255;
    uint32_t overlap=(uint64_t)(length/4 < 480 ? length/4 : 480)*h->param[3]/255;
    int32_t step=fh_speed(h->param[2]);
    /* One motor drives all heads, including those running in reverse. */
    step=(int64_t)step*motor_q16/65536;
    int64_t end=(int64_t)length<<16;
    uint32_t room=total-length-base;
    uint32_t scatter=(uint64_t)(room<length ? room : length)*h->param[3]/255;
    if (!c->active || c->phase>=end) {
        c->phase=step<0 ? end-65536 : 0;
        c->scatter=0;
        c->next_scatter=scatter_offset(c,voice,scatter);
        c->active=true;
    }
    if (c->scatter>scatter) c->scatter=scatter;
    if (c->next_scatter>scatter) c->next_scatter=scatter;
    if (!step) return;
    for (unsigned i=0; i<FH_BLOCK; i++) {
        uint32_t at=(uint32_t)(c->phase>>16);
        fh_frame v=read(clip,voice,base+c->scatter+at);
        unsigned edge=step>0 ? length-1-at : at;
        if (edge<overlap) {
            unsigned second=step>0 ? overlap-1-edge : length-overlap+edge;
            fh_frame w=read(clip,voice,base+c->next_scatter+second);
            unsigned wet=(overlap-edge)*256/overlap;
            v.l=blend(v.l,w.l,wet); v.r=blend(v.r,w.r,wet);
        }
        sum[i][0]+=v.l; sum[i][1]+=v.r;
        c->phase+=step;
        int64_t period=(int64_t)(length-overlap)<<16;
        if (c->phase<0 || c->phase>=end) {
            while (c->phase<0) c->phase+=period;
            while (c->phase>=end) c->phase-=period;
            c->scatter=c->next_scatter;
            c->next_scatter=scatter_offset(c,voice,scatter);
        }
    }
}

static int triangle(uint32_t phase)
{
    unsigned x=phase>>23;
    return x<256 ? x : 511-x;
}

static void effect(fh_fx_memory *m, const fh_slot *slot, fh_frame buf[])
{
    const uint8_t *p=slot->param;
    if (m->kind!=slot->kind) { memset(m,0,sizeof(*m)); m->kind=slot->kind; }
    if (!m->kind) return;
    for (unsigned i=0; i<FH_BLOCK; i++) {
        int l=buf[i].l, r=buf[i].r, mid=(l+r)/2;
        if (m->kind==FH_FILTER) {
            int in[2]={l,r};
            for (int ch=0;ch<2;ch++) {
                int drive=sat(in[ch]*(256+p[2]*3)/256);
                int freq=2+(p[0]*p[0]>>9);
                int high=drive-m->low[ch]-(m->band[ch]*(250-(p[1]*3/4))>>8);
                m->band[ch]=sat(m->band[ch]+(high*freq>>8));
                m->low[ch]=sat(m->low[ch]+(m->band[ch]*freq>>8));
                in[ch]=sat(blend(in[ch],m->low[ch],p[3]));
            }
            buf[i]=(fh_frame){in[0],in[1]};
            continue;
        }
        unsigned index=m->clock&2047;
        int wet;
        if (m->kind==FH_WOBBLE) {
            m->wow+=25000u+p[0]*1700u; m->flutter+=700000u+p[2]*7000u;
            unsigned delay=1+(triangle(m->wow)*p[1]>>8)+(triangle(m->flutter)*p[3]>>11);
            wet=(p[1] || p[3]) ? m->ring[(index-delay)&2047] : mid; m->ring[index]=mid;
            buf[i]=(fh_frame){sat(l+wet-mid),sat(r+wet-mid)};
        } else if (m->kind==FH_ECHO) {
            /* Quarter-rate feedback line gives each slot up to 305 ms. */
            unsigned delay=40+p[0]*7;
            index=(m->clock>>2)&2047;
            wet=m->ring[(index-delay)&2047];
            m->low[0]+=(wet-m->low[0])*(256-p[2]*7/8)>>8;
            m->low[1]+=(mid-m->low[1])/2;
            if ((m->clock&3)==3) m->ring[index]=sat(m->low[1]+(m->low[0]*(p[1]*15/16)>>8));
            buf[i]=(fh_frame){sat(l+(wet*p[3]>>8)),sat(r+(wet*p[3]>>8))};
        } else {
            /* Two independently damped feedback combs feed a short allpass. */
            unsigned a=m->clock&1023, b=m->clock&511;
            int tap_a=m->ring[(a-167-p[0]*3)&1023];
            int tap_b=m->ring[1024+((b-101-p[0])&511)];
            int damping=256-p[2]*7/8, feedback=100+p[1]*147/255;
            m->low[0]+=(tap_a-m->low[0])*damping>>8;
            m->low[1]+=(tap_b-m->low[1])*damping>>8;
            m->ring[a]=sat(mid+(m->low[0]*feedback>>8));
            m->ring[1024+b]=sat(mid+(m->low[1]*feedback>>8));
            int x=(tap_a+tap_b)/2, delayed=m->ring[1536+((b-73)&511)];
            wet=delayed-x/2;
            m->ring[1536+b]=sat(x+wet/2);
            buf[i]=(fh_frame){sat(l+(wet*p[3]>>8)),sat(r+(wet*p[3]>>8))};
        }
        m->clock++;
    }
}

/* Match the upstream tape motor at the same 5.33 ms block cadence. */
static int32_t motor_speed(int32_t speed, bool play)
{
    int32_t target=play ? 65536 : 0;
    int32_t delta=target-speed;
    if (delta>-64 && delta<64) return target;
    return speed+delta/50;
}

/* Fade just the bottom of the pitch sweep. This also silences the effect
 * returns smoothly before the heads park and the feedback lines clear. */
static int32_t motor_gain(int32_t speed)
{
    return speed<4096 ? speed*16 : 65536;
}

void fh_render(fh_engine *e, const fh_patch *p, const fh_clip clips[4], fh_reader read,
               bool playing, fh_frame out[FH_BLOCK])
{
    int32_t previous_speed=e->motor_q16;
    e->motor_q16=motor_speed(previous_speed,playing);
    int32_t master[FH_BLOCK][2]={0};
    for (unsigned t=0;t<4;t++) {
        int32_t sum[FH_BLOCK][2]={0};
        const fh_track *tr=&p->track[t];
        bool swapped=clips[t].id!=e->previous[t].id || clips[t].first!=e->previous[t].first;
        fh_frame outgoing[64];
        if (swapped && e->motor_q16 && previous_speed) {
            unsigned old_count=0;
            for (unsigned h=0;h<4;h++) {
                old_count+=tr->head[h].enabled!=0;
                head_block(&e->voice[t][h],&tr->head[h],&e->previous[t],t*4+h,read,e->motor_q16,sum);
            }
            if (!old_count) old_count=1;
            for (unsigned i=0;i<64;i++) outgoing[i]=(fh_frame){
                sum[i][0]/(int)old_count,sum[i][1]/(int)old_count};
            memset(sum,0,sizeof(sum));
        }
        if (swapped || !e->motor_q16) memset(e->voice[t],0,sizeof(e->voice[t]));
        e->previous[t]=clips[t];
        if (!e->motor_q16) {
            if (previous_speed) memset(e->fx[t],0,sizeof(e->fx[t]));
            continue;
        }
        unsigned active=0;
        for (unsigned h=0;h<4;h++) {
            active+=tr->head[h].enabled!=0;
            head_block(&e->voice[t][h],&tr->head[h],&clips[t],t*4+h,read,e->motor_q16,sum);
        }
        if (!active) active=1;
        for (unsigned i=0;i<FH_BLOCK;i++) {
            fh_frame v={sum[i][0]/(int)active,sum[i][1]/(int)active};
            if (swapped && previous_speed && i<64) {
                v.l=blend(outgoing[i].l,v.l,i*4);
                v.r=blend(outgoing[i].r,v.r,i*4);
            }
            e->mix[i]=v;
        }
        for (unsigned s=0;s<4;s++) effect(&e->fx[t][s],&tr->fx[s],e->mix);
        for (unsigned i=0;i<FH_BLOCK;i++) {
            fh_frame v=e->mix[i];
            if (!tr->muted) {
                master[i][0]+=v.l*tr->level/255;
                master[i][1]+=v.r*tr->level/255;
            }
        }
    }
    int32_t from=motor_gain(previous_speed), to=motor_gain(e->motor_q16);
    for (int i=0;i<FH_BLOCK;i++) {
        fh_frame v={sat(master[i][0]),sat(master[i][1])};
        if (from!=65536 || to!=65536) {
            int32_t gain=from+(to-from)*(i+1)/FH_BLOCK;
            v.l=(int32_t)v.l*gain/65536;
            v.r=(int32_t)v.r*gain/65536;
        }
        out[i]=v;
    }
}
