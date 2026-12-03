#include "panel.h"
#include "library.inc"

static fh_engine instrument;
static fh_patch patch;
static fh_panel panel;
static bool patch_dirty, save_failed, faders_seeded;
static uint32_t last_edit;
static atomic_t misses, render_peak;
static atomic_t sample_id[4];
static atomic_t fetching;
K_MUTEX_DEFINE(model_lock);
K_MUTEX_DEFINE(media_lock);
K_MSGQ_DEFINE(sound_queue,sizeof(fh_frame)*FH_BLOCK,4,4);
struct browse_event { uint8_t track; int8_t direction; };
K_MSGQ_DEFINE(browse_queue,sizeof(struct browse_event),8,1);
static struct k_thread producer;
K_THREAD_STACK_DEFINE(producer_stack,6144);
static void edited(void) { patch_dirty=true; last_edit=k_uptime_get_32(); }

static void produce(void *a,void *b,void *c)
{
    fh_frame next[FH_BLOCK];
    for (;;) {
        k_mutex_lock(&media_lock,K_FOREVER);
        k_mutex_lock(&model_lock,K_FOREVER);
        fh_patch current=patch;
        bool play=panel.playing;
        k_mutex_unlock(&model_lock);
        struct browse_event ev;
        if (k_msgq_get(&browse_queue,&ev,K_NO_WAIT)==0 && browse_clip(ev.track,ev.direction)) {
            atomic_set(&sample_id[ev.track],clips[ev.track].id);
            k_mutex_lock(&model_lock,K_FOREVER); edited(); k_mutex_unlock(&model_lock);
        }
        uint32_t begin=DWT->CYCCNT;
        fh_render(&instrument,&current,clips,read_sample,play,next);
        uint32_t us=(DWT->CYCCNT-begin)/64;
        atomic_set(&fetching,instrument.motor_q16!=0);
        if (instrument.motor_q16 && us>(uint32_t)atomic_get(&render_peak)) atomic_set(&render_peak,us);
        k_mutex_unlock(&media_lock);
        k_msgq_put(&sound_queue,next,K_FOREVER);
    }
}

static void sampler_audio(int16_t *dst)
{
    static fh_frame data[FH_BLOCK];
    if (k_msgq_get(&sound_queue,data,K_NO_WAIT)!=0) {
        if (atomic_get(&fetching)) atomic_inc(&misses);
        fill_block(dst); return;
    }
    static int previous_gain=45;
    int gain=g_master_vol_q8;
    for(unsigned i=0;i<FH_BLOCK;i++){
        int q=previous_gain+(gain-previous_gain)*(int)(i+1)/FH_BLOCK;
        dst[4*i]=dst[4*i+2]=data[i].l*q/256;
        dst[4*i+1]=dst[4*i+3]=data[i].r*q/256;
    }
    previous_gain=gain;
}

static bool save_if_dirty(void)
{
    /* Caller is the control thread. Exclude browsing and sector reads for
     * the entire flash commit so its sample IDs match the patch. */
    k_mutex_lock(&media_lock,K_FOREVER);
    k_mutex_lock(&model_lock,K_FOREVER);
    bool ok=!patch_dirty || save_patch(&patch);
    if (ok) patch_dirty=false;
    save_failed=!ok;
    k_mutex_unlock(&model_lock);
    k_mutex_unlock(&media_lock);
    return ok;
}

/* Same binary request/response framing on the USB and radio transports.
 * 0x70 reads a track. 0x71 assigns an effect. Both return the track state. */
static unsigned sampler_request(const uint8_t q[24],uint8_t reply[96])
{
    if (memcmp(q,"SPQ1",4) || app_crc(q,22)!=sys_get_le16(q+22)) return 0;
    memset(reply,0,96); memcpy(reply,"SPR1",4); memcpy(reply+4,q+4,3);
    unsigned t=q[8],size=0; uint8_t *d=reply+12;
    k_mutex_lock(&model_lock,K_FOREVER);
    if (q[6]==1 && q[7]==0) { memcpy(d,"APP1\1FH01",9); size=9; }
    else if ((q[6]==0x70 && q[7]==1) || (q[6]==0x71 && q[7]==3)) {
        if (t>=4 || (q[6]==0x71 && !fh_assign(&patch,t,q[9],q[10]))) reply[7]=2;
        else {
            if (q[6]==0x71) {
                edited();
                if (panel.mode==FH_FX_PAGE && panel.track==t && panel.page==q[9])
                    memset(panel.picked,0,sizeof(panel.picked));
            }
            fh_track *tr=&patch.track[t];
            memcpy(d,"FHS1",4); d[4]=t; d[5]=panel.playing; d[6]=tr->level; d[7]=tr->muted;
            sys_put_le32(atomic_get(&sample_id[t]),d+8);
            for(unsigned i=0;i<4;i++){
                d[12+i*5]=tr->head[i].enabled; memcpy(d+13+i*5,tr->head[i].param,4);
                d[32+i*5]=tr->fx[i].kind; memcpy(d+33+i*5,tr->fx[i].param,4);
            }
            sys_put_le32(atomic_get(&misses),d+52); sys_put_le32(atomic_get(&render_peak),d+56);
            d[60]=admitted; d[61]=save_failed; d[62]=patch_dirty;
            size=63;
        }
    } else reply[7]=5;
    k_mutex_unlock(&model_lock);
    sys_put_le16(size,reply+8); sys_put_le16(app_crc(reply,12+size),reply+12+size);
    return size+14;
}

static void serial_service(void)
{
    static uint8_t request[24],n;
    uint8_t b,reply[96];
    for(unsigned count=0;count<96 && uart_poll_in(cdc,&b)==0;count++){
        if (n<4 && b!=(uint8_t)"SPQ1"[n]) n=0;
        if (n || b=='S') request[n++]=b;
        if (n==24) {
            unsigned length=sampler_request(request,reply);
            for(unsigned i=0;i<length;i++) uart_poll_out(cdc,reply[i]);
            n=0;
        }
    }
}

#include "radio.inc"

static int stable_input(int value,int *candidate,int *stable,unsigned *runs)
{
    if (value!=*candidate) { *candidate=value; *runs=1; }
    else if (*runs<2 && ++*runs==2) *stable=value;
    return *stable;
}

static void panel_lights(void)
{
    for(unsigned i=0;i<4;i++) {
        fh_track *tr=&patch.track[panel.track];
        bool selected=panel.mode!=FH_MIX && i==panel.page;
        bool enabled=panel.mode==FH_MIX ? atomic_get(&sample_id[i]) && !patch.track[i].muted :
                     panel.mode==FH_HEAD_PAGE ? tr->head[i].enabled : tr->fx[i].kind!=FH_EMPTY;
        if (panel.mode==FH_MIX ? (panel.playing && i==0) : i==panel.track) led_on(i);
        else led_off(i);
        if (selected || enabled) {
            track_level(i,selected ? ((k_uptime_get_32()/250)&1 ? 255 : 64) : 120);
            track_led_on(i);
        } else track_led_off(i);
    }
}

static void sampler_run(void)
{
    fh_defaults(&patch); fh_panel_init(&panel);
    if (!open_library(&patch)) memset(clips,0,sizeof(clips));
    for(unsigned t=0;t<4;t++) atomic_set(&sample_id[t],clips[t].id);
    g_master_vol_q8=g_vol_table[patch.volume];
    codec_init(); audio_init(); hp_init();
    struct usbd_context *ctx=sample_usbd_setup_device(NULL);
    if (ctx && usbd_unregister_class(ctx,"uac2_0",USBD_SPEED_FS,1)==0 &&
        usbd_init(ctx)==0 && usbd_enable(ctx)==0) uart_irq_rx_enable(cdc);
    k_thread_create(&producer,producer_stack,K_THREAD_STACK_SIZEOF(producer_stack),
        produce,NULL,NULL,NULL,K_PRIO_PREEMPT(4),0,K_NO_WAIT);
    sampler_radio_start();
    int key_c=-1,key=-1,rock_c=-1,rock=-1,last_rock=-1,headphones=-1;
    unsigned kr=0,rr=0,passes=0;
    for (;;) {
        feed_wdt(); ladder_scan();
        int raw=ladder_read(&adc_ladder[LAD_TRACKS]);
        int decoded=raw>=925 && raw<1044 ? 5 : raw>=1256 && raw<1347 ? 6 : (int)decode_tracks(raw);
        stable_input(decoded,&key_c,&key,&kr);
        int side=decode_vol(ladder_read(&adc_ladder[LAD_VOL]));
        stable_input(side,&rock_c,&rock,&rr);
        uint8_t values[4];
        for(unsigned i=0;i<4;i++){
            int adc=ladder_read(&adc_ladder[LAD_FADER0+i]);
            values[i]=adc<0 ? panel.last[i] : adc>=3700 ? 255 : adc*255/3700;
        }
        k_mutex_lock(&model_lock,K_FOREVER);
        fh_patch before=patch;
        if (!faders_seeded) { memcpy(panel.last,values,4); faders_seeded=true; }
        int action=fh_keys(&panel,&patch,key,pwr_pressed(),k_uptime_get_32());
        fh_faders(&panel,&patch,values);
        if (memcmp(&before,&patch,sizeof(patch))) edited();
        if (rock!=last_rock && rock!=VOL_NONE && panel.mode!=FH_MIX &&
            (rock==VOL_TEMPO_DOWN || rock==VOL_TEMPO_UP)){
            struct browse_event ev={panel.track,rock==VOL_TEMPO_UP?1:-1};
            (void)k_msgq_put(&browse_queue,&ev,K_NO_WAIT);
        }
        if (rock!=last_rock && (rock==VOL_UP || rock==VOL_DOWN)) {
            int v=patch.volume+(rock==VOL_UP ? 1 : -1);
            if (v>=0 && v<=VOL_STEPS) {
                patch.volume=v; g_master_vol_q8=g_vol_table[v]; edited();
            }
        }
        last_rock=rock;
        bool idle_save=!panel.playing && !atomic_get(&fetching) && admitted && patch_dirty && k_uptime_get_32()-last_edit>1500;
        panel_lights();
        k_mutex_unlock(&model_lock);
        if (idle_save && !save_if_dirty()) last_edit=k_uptime_get_32();
        if (action==FH_POWER || action==FH_DFU || (action==FH_DRIVE && usb_present())) {
            if (!admitted || save_if_dirty()) {
                k_mutex_lock(&media_lock,K_FOREVER);
                sampler_radio_off();
                if (action==FH_POWER) power_off();
                else {
                    if(action==FH_DFU) NRF_POWER->GPREGRET=0x57;
                    else NRF_POWER->GPREGRET2=0xa8;
                    __DSB(); NVIC_SystemReset();
                }
            }
        }
        serial_service(); sampler_radio_service();
        if (!(passes++%24)) {
            int present=hp_detect_connected();
            if (present>=0 && present!=headphones) { headphones=present; tas_set_speaker(!present); }
        }
        k_msleep(8);
    }
}
