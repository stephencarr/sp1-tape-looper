/* Native regression tests exercise exactly the firmware renderer and panel. */
#include "../tools/capacity422/runtime/sampler/panel.h"
#include "../tools/capacity422/runtime/sampler/journal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static fh_engine engine;
static fh_patch patch;
static fh_clip clips[4];
static fh_frame output[FH_BLOCK];
static unsigned reads[16], first[16], last[16];
static bool constant;
static fh_frame sample(const fh_clip *clip,unsigned voice,uint32_t frame)
{
    assert(voice<16 && frame<clip->frames);
    if (!reads[voice]++) first[voice]=frame;
    last[voice]=frame;
    int v=constant ? (clip->id==1 ? -12000 : 12000) : (int)(frame%8000)-4000;
    return (fh_frame){v,constant ? -v : v/2};
}
static void render(bool play)
{
    memset(reads,0,sizeof(reads));
    fh_render(&engine,&patch,clips,sample,play,output);
}
static void reset(void)
{
    memset(&engine,0,sizeof(engine)); fh_defaults(&patch); constant=false;
    for(unsigned i=0;i<4;i++) clips[i]=(fh_clip){.id=i+1,.frames=48013};
}
static void playback(void)
{
    reset(); render(false);
    assert(fh_speed(0)==-131072 && fh_speed(64)==0 && fh_speed(128)==65536 && fh_speed(255)==131072);
    engine.motor_q16=65536; /* steady-speed reference reader positions */
    render(true);
    for(unsigned v=0;v<16;v++)assert(reads[v]==(v%4==0 ? FH_BLOCK : 0));
    assert(first[0]==0 && last[0]==127);
    for(unsigned t=0;t<4;t++)for(unsigned h=0;h<4;h++){
        patch.track[t].head[h].enabled=1;patch.track[t].head[h].param[0]=h*40;
    }
    render(true);for(unsigned v=0;v<16;v++)assert(reads[v]==FH_BLOCK);
    assert(first[0]==128 && first[1]!=first[2]);
    reset(); engine.motor_q16=65536;
    patch.track[0].head[0].param[2]=0;render(true);
    assert(first[0]==clips[0].frames-1 && last[0]==first[0]-254);
    patch.track[0].head[0].param[2]=64;render(true);assert(!reads[0]);
    /* A single-frame source and hard reverse remain bounded at all speeds. */
    clips[2].id++;clips[2].frames=1;
    for(unsigned k=0;k<256;k++){
        for(unsigned h=0;h<4;h++){fh_head *head=&patch.track[2].head[h];
            head->param[1]=k;head->param[2]=k;head->param[3]=255;}
        render(true);
    }
    reset(); engine.motor_q16=65536; constant=true;
    for(unsigned t=1;t<4;t++) clips[t].frames=0;
    patch.track[0].level=255;
    render(true);assert(output[127].l==-12000);
    clips[0].id=5;render(true);
    assert(output[0].l==-12000 && output[32].l==0 && output[64].l==12000);
    assert(output[127].r==-12000);
    patch.track[0].muted=1;render(true);
    assert(output[127].l==0 && output[127].r==0);
}
static void tape_transport(void)
{
    reset();
    for(unsigned t=0;t<4;t++){
        clips[t].frames=1000000;
        for(unsigned h=0;h<4;h++){
            patch.track[t].head[h].enabled=1;
            patch.track[t].head[h].param[2]=h%2 ? 0 : 128;
        }
    }
    fh_patch saved=patch;
    render(true);
    assert(last[0]>0 && last[0]<10);
    unsigned blocks=0;
    while(engine.motor_q16<65536 && ++blocks<500){
        int32_t prior=engine.motor_q16;
        render(true);
        assert(engine.motor_q16>prior);
    }
    assert(engine.motor_q16==65536);
    render(false);
    for(unsigned voice=0;voice<16;voice++){
        assert(reads[voice]==FH_BLOCK);
        int distance=(int)last[voice]-(int)first[voice];
        if(voice%2) assert(distance<0 && distance>-254);
        else assert(distance>0 && distance<127);
    }
    for(unsigned i=0;i<30;i++)render(false);
    int32_t coasting=engine.motor_q16;
    uint32_t pos=last[0];
    render(true);
    assert(engine.motor_q16>coasting && engine.motor_q16<65536);
    assert(first[0]>=pos && first[0]<=pos+1);
    blocks=0;
    while(engine.motor_q16 && ++blocks<500){
        int32_t prior=engine.motor_q16;
        render(false);
        assert(engine.motor_q16<prior);
    }
    assert(engine.motor_q16==0);
    for(unsigned i=0;i<FH_BLOCK;i++)assert(output[i].l==0 && output[i].r==0);
    for(unsigned v=0;v<16;v++)assert(reads[v]==0);
    render(true);
    assert(first[0]==0 && first[1]==clips[0].frames-1);
    assert(!memcmp(&patch,&saved,sizeof(saved)));
}

static void gestures(void)
{
    fh_panel u;fh_panel_init(&u);fh_defaults(&patch);
    fh_keys(&u,&patch,2,false,10);fh_keys(&u,&patch,-1,false,40);
    assert(!patch.track[2].muted);
    fh_keys(&u,&patch,2,false,170);fh_keys(&u,&patch,-1,false,200);
    assert(u.mode==FH_HEAD_PAGE && u.track==2 && u.page==0 && !patch.track[2].muted);
    fh_keys(&u,&patch,3,false,240);fh_keys(&u,&patch,3,false,795);
    assert(u.page==3 && patch.track[2].head[3].enabled);
    fh_keys(&u,&patch,3,false,990);assert(patch.track[2].head[3].enabled);
    fh_keys(&u,&patch,-1,false,1000);fh_keys(&u,&patch,1,true,1100);
    fh_keys(&u,&patch,-1,false,1150);assert(u.mode==FH_FX_PAGE && u.track==1);
    fh_keys(&u,&patch,3,false,1200);fh_keys(&u,&patch,-1,false,1250);
    assert(u.mode==FH_FX_PAGE && u.page==3);
    fh_keys(&u,&patch,-1,true,1300);fh_keys(&u,&patch,-1,false,1350);assert(u.mode==FH_MIX);
    fh_keys(&u,&patch,0,false,1400);fh_keys(&u,&patch,-1,false,1440);
    fh_keys(&u,&patch,-1,false,1750);assert(patch.track[0].muted);
    uint8_t values[4]={80,80,80,80};memcpy(u.last,values,4);
    fh_faders(&u,&patch,values);assert(patch.track[0].level==192);
    values[0]=200;fh_faders(&u,&patch,values);assert(patch.track[0].level==200);
    fh_keys(&u,&patch,4,false,1800);assert(u.playing);
    assert(!fh_assign(&patch,4,0,1) && !fh_assign(&patch,0,4,1) && !fh_assign(&patch,0,0,5));
}
static void edit_all_pages(void)
{
    fh_panel u;
    fh_panel_init(&u);
    fh_defaults(&patch);
    uint32_t now=0;
    for(unsigned t=0;t<FH_TRACKS;t++){
        for(unsigned fx=0;fx<2;fx++){
            fh_keys(&u,&patch,t,fx!=0,now+=20);
            fh_keys(&u,&patch,-1,false,now+=20);
            if(!fx){
                fh_keys(&u,&patch,t,false,now+=70);
                fh_keys(&u,&patch,-1,false,now+=20);
            }
            for(unsigned page=0;page<4;page++){
                fh_keys(&u,&patch,page,false,now+=20);
                fh_keys(&u,&patch,-1,false,now+=20);
                assert(u.track==t && u.page==page && u.mode==(fx ? FH_FX_PAGE : FH_HEAD_PAGE));
                const uint8_t *target=fx ? patch.track[t].fx[page].param : patch.track[t].head[page].param;
                uint8_t pickup[4];memcpy(pickup,target,4);
                fh_faders(&u,&patch,pickup);
                fh_patch expected=patch;
                const uint8_t moved[4]={1,254,31,181}, ends[4]={0,255,31,181};
                fh_faders(&u,&patch,moved);fh_faders(&u,&patch,ends);
                uint8_t *params=fx ? expected.track[t].fx[page].param : expected.track[t].head[page].param;
                memcpy(params,ends,4);
                assert(!memcmp(&expected,&patch,sizeof(patch)));
            }
            fh_keys(&u,&patch,-1,true,now+=20);fh_keys(&u,&patch,-1,false,now+=20);
            assert(u.mode==FH_MIX);
        }
    }
}

static void swap_keeps_other_tracks_running(void)
{
    reset(); engine.motor_q16=65536;
    render(true);
    clips[1].id=90;
    clips[1].frames=911;
    fh_patch before=patch;
    render(true);
    assert(last[4]==FH_BLOCK-1);
    for(unsigned t=0;t<4;t++){
        if(t==1)continue;
        assert(first[t*4]==FH_BLOCK && last[t*4]==2*FH_BLOCK-1);
    }
    assert(!memcmp(&patch,&before,sizeof(patch)));
}

static void effects(void)
{
    for(unsigned kind=1;kind<=4;kind++){
        reset();engine.motor_q16=65536;for(unsigned t=1;t<4;t++)clips[t].frames=0;
        patch.track[0].level=255;assert(fh_assign(&patch,0,3,kind));
        bool changed=false;
        for(unsigned n=0;n<60;n++){
            render(true);for(unsigned i=0;i<FH_BLOCK;i++)
                if(output[i].l!=(int)((n*FH_BLOCK+i)%8000)-4000)changed=true;
        }
        assert(changed);
        assert(patch.track[1].fx[3].kind==FH_EMPTY);
    }
    reset();
    for(unsigned t=0;t<4;t++) for(unsigned h=0;h<4;h++){
        patch.track[t].head[h]=(fh_head){1,{h*40,30,220,210}};
        assert(fh_assign(&patch,t,h,h+1));
    }
    clock_t start=clock();
    for(unsigned i=0;i<1000;i++)render(true);
    printf("1000 native blocks, 16 heads + 16 FX: %.1f ms CPU (synthetic RAM reader)\n",
           1000.0*(clock()-start)/CLOCKS_PER_SEC);
}
static uint8_t flash[FH_RECORD_BYTES*FH_RECORDS];
static unsigned calls,fail_at;
static bool rd(unsigned off,void *p,unsigned n){
    assert(off+n<=sizeof(flash));memcpy(p,flash+off,n);return true;
}
static bool wr(unsigned off,const void *p,unsigned n){
    assert(!(off%4) && !(n%4) && off+n<=sizeof(flash));
    unsigned limit=++calls==fail_at ? n/2 : n;
    for(unsigned i=0;i<limit;i++){
        uint8_t byte=((const uint8_t*)p)[i];
        assert((flash[off+i]&byte)==byte);flash[off+i]=byte;
    }
    return limit==n;
}
static bool erase(unsigned off){
    assert(off==0 || off==FH_PAGE_BYTES);
    memset(flash+off,255,FH_PAGE_BYTES);return true;
}
static void persistence(void){
    const fh_flash io={rd,wr,erase};
    fh_settings s={0},loaded={0}; fh_defaults(&s.patch);
    fh_journal j;memset(flash,255,sizeof(flash));
    assert(fh_restore(&io,&j,&loaded) && !j.found);
    for(unsigned generation=1;generation<85;generation++){
        s.audio[2]=generation;s.node[2]=generation+33;
        assert(fh_store(&io,&j,&s));assert(fh_restore(&io,&j,&loaded) && j.found);
        assert(loaded.audio[2]==generation && loaded.node[2]==generation+33);
        /* Tear the body or final commit, including at bank rotation. */
        fail_at=calls+1+(generation%2);s.audio[2]=999;
        assert(!fh_store(&io,&j,&s));fail_at=0;
        assert(fh_restore(&io,&j,&loaded) && j.found && loaded.audio[2]==generation);
    }
    flash[j.record*FH_RECORD_BYTES+50]^=4;
    assert(fh_restore(&io,&j,&loaded) && j.found && loaded.audio[2]==83);
}
int main(void){tape_transport();playback();gestures();edit_all_pages();swap_keeps_other_tracks_running();persistence();effects();puts("Four Heads regressions passed");}
