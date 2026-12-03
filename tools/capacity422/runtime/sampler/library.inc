/* Exclusive eMMC owner. Only the producer calls these routines after boot. */
#include "../src/admit.h"
#include "../src/diskio.h"
#include "../../paged/music.h"
#include <zephyr/sys/byteorder.h>

static FATFS volume;
static FIL catalog_file;
static cat422_workspace catalog;
static uint8_t mount_scratch[1024];
static uint32_t sector_count;
static bool admitted;
static cat422_lane lanes[4];
static uint32_t selected_node[4];
static fh_clip clips[4];
static uint32_t read_errors;

static bool sectors_read(void *ctx, uint32_t at, void *buf, uint32_t count)
{
    ARG_UNUSED(ctx);
    if (!count || at>=sector_count || count>sector_count-at) return false;
    feed_wdt();
    return emmc_read_blocks(at,buf,count);
}

static bool reject_write(void *ctx,uint32_t at,const void *buf,uint32_t n) { return false; }
static bool read_only_sync(void *ctx) { return true; }
DSTATUS disk_initialize(BYTE drive) { return drive || !sector_count ? STA_NOINIT : 0; }
DSTATUS disk_status(BYTE drive) { return disk_initialize(drive); }
DRESULT disk_read(BYTE drive,BYTE *buf,LBA_t at,UINT n)
{
    return !drive && sectors_read(NULL,at,buf,n) ? RES_OK : RES_ERROR;
}
DRESULT disk_ioctl(BYTE drive,BYTE cmd,void *p)
{
    if (drive || !sector_count) return RES_NOTRDY;
    switch(cmd) {
    case CTRL_SYNC: return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t*)p=sector_count; break;
    case GET_SECTOR_SIZE: *(WORD*)p=512; break;
    case GET_BLOCK_SIZE: *(DWORD*)p=1; break;
    default: return RES_PARERR;
    }
    return RES_OK;
}

static bool node_record(unsigned t,uint32_t node,uint8_t rec[32])
{
    return node && pg422_get(&catalog.index,node,rec) &&
           sys_get_le32(rec)==4 && sys_get_le32(rec+12)==t;
}

static bool select_clip(unsigned t,uint32_t node)
{
    uint32_t audio=lanes[t].audio, annotation=lanes[t].annotation;
    if (node) {
        uint8_t rec[32];
        if (!node_record(t,node,rec)) return false;
        audio=sys_get_le32(rec+4); annotation=sys_get_le32(rec+8);
    }
    take_metadata meta;
    pool_object obj;
    if (!cat422_take_objects(&catalog,&catalog.device,audio,annotation,&meta,&obj)) return false;
    uint32_t blocks=meta.loop_blocks ? meta.loop_blocks : obj.blocks;
    uint64_t limit=(uint64_t)blocks*meta.frames_per_block;
    uint32_t frames=meta.frames<limit ? meta.frames : (uint32_t)limit;
    clips[t]=(fh_clip){obj.first,frames/2+(frames&1),blocks,audio,meta.frames_per_block};
    selected_node[t]=node;
    return true;
}

static bool browse_clip(unsigned t,int direction)
{
    const cat422_lane *lane=&lanes[t];
    uint32_t next=direction>0 ? lane->head : lane->tail;
    if (selected_node[t]) {
        uint8_t rec[32];
        if (!node_record(t,selected_node[t],rec)) return false;
        next=sys_get_le32(rec+(direction>0 ? 20 : 16));
        if (!next && lane->audio && !lane->selected && select_clip(t,0)) return true;
        if (!next) next=direction>0 ? lane->head : lane->tail;
    }
    return next && select_clip(t,next);
}

#include "journal.h"
#include <zephyr/drivers/flash.h>
/* The packager reserves these two pages in our normal-runtime partition. */
#define FH_SETTINGS_BASE 0x7a000u
_Static_assert(CONFIG_FLASH_LOAD_OFFSET+CONFIG_FLASH_LOAD_SIZE==FH_SETTINGS_BASE,
               "The two settings pages must follow the sampler code");
static const struct device *const settings_flash=DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
static fh_journal journal;
static bool flash_ok;
static bool settings_read(unsigned offset,void *p,unsigned n)
{
    return offset<=8192 && n<=8192-offset && flash_read(settings_flash,FH_SETTINGS_BASE+offset,p,n)==0;
}
static bool settings_write(unsigned offset,const void *p,unsigned n)
{
    return offset<=8192 && n<=8192-offset && flash_write(settings_flash,FH_SETTINGS_BASE+offset,p,n)==0;
}
static bool settings_erase(unsigned offset)
{
    return (offset==0 || offset==FH_PAGE_BYTES) && flash_erase(settings_flash,FH_SETTINGS_BASE+offset,FH_PAGE_BYTES)==0;
}
static const fh_flash journal_io={settings_read,settings_write,settings_erase};
static bool save_patch(const fh_patch *p)
{
    fh_settings s={.patch=*p};
    memcpy(s.node,selected_node,sizeof(s.node));
    for(unsigned t=0;t<4;t++)s.audio[t]=clips[t].id;
    return flash_ok && fh_store(&journal_io,&journal,&s);
}

static bool open_library(fh_patch *p)
{
    fh_settings saved;
    flash_ok=device_is_ready(settings_flash) && fh_restore(&journal_io,&journal,&saved);
    bool restore=flash_ok && journal.found;
    if (restore) *p=saved.patch;
    if (!emmc_init()) return false;
    g_emmc_clk_half_us=0;
    if (!emmc_read_ext_csd(mount_scratch)) return false;
    sector_count=sys_get_le32(mount_scratch+212);
    pool_io raw={.read=sectors_read,.write=reject_write,.sync=read_only_sync,.device_blocks=sector_count}, mapped;
    if (f_mount(&volume,"",1)!=FR_OK ||
        !music_fat_admit_paged(&volume,raw,&mapped,mount_scratch,&catalog_file) ||
        !cat422_banks_open(&catalog.index,&catalog.checkpoint,&catalog.device,mapped)) return false;
    for(unsigned t=0;t<4;t++){
        if (!cat422_lane_read(&catalog.index,t,&lanes[t])) return false;
        if (restore && select_clip(t,saved.node[t]) && clips[t].id==saved.audio[t]) continue;
        if (!select_clip(t,lanes[t].selected) && !select_clip(t,0) && lanes[t].head)
            (void)select_clip(t,lanes[t].head);
    }
    admitted=true;
    return true;
}

/* Two sectors per head keep the two ends of an overlap resident. Decode A7
 * once per sector. P14S and P16M also share this native-rate stereo cache. */
typedef struct { uint32_t lba; bool valid; fh_frame pcm[248]; } sample_page;
static sample_page pages[16][2];
static unsigned recent[16];
static uint8_t audio_sector[512];
static int16_t old_left[280],old_right[280];
static fh_frame read_sample(const fh_clip *c,unsigned voice,uint32_t frame)
{
    unsigned per=c->spb/2;
    uint32_t block=frame/per, at=c->first+block;
    if (block>=c->blocks) return (fh_frame){0};
    unsigned way=recent[voice];
    sample_page *page=&pages[voice][way];
    if (!page->valid || page->lba!=at) {
        way^=1; page=&pages[voice][way];
        if (!page->valid || page->lba!=at) {
            /* Heads sharing a sector also share its read and decode cost. */
            for (unsigned peer=voice&~3u;peer<(voice&~3u)+4;peer++) {
                if (peer==voice) continue;
                sample_page *hit=&pages[peer][recent[peer]];
                if (hit->valid && hit->lba==at) {
                    *page=*hit; recent[voice]=way;
                    return page->pcm[frame%per];
                }
            }
            if (!sectors_read(NULL,at,audio_sector,1)) {
                read_errors++;
                memset(page->pcm,0,sizeof(page->pcm));
            } else if (audio_sector[11]==P14S_MARK && audio_sector[2]==(per==248 ? 0x36 : 0x34)) {
                for(unsigned k=0;k<per;k++) {
                    int32_t l,r; native439_pair(audio_sector,c->spb,k,&l,&r);
                    page->pcm[k]=(fh_frame){l,r};
                }
            } else if (per==140 && audio_sector[11]==0 && sys_get_le16(audio_sector+12)==280) {
                a7_decode_block_i(audio_sector,old_left,old_right);
                for(unsigned k=0;k<per;k++) page->pcm[k]=(fh_frame){old_left[k*2],old_right[k*2]};
            } else {
                memset(page->pcm,0,sizeof(page->pcm));
            }
            page->lba=at; page->valid=true;
        }
        recent[voice]=way;
    }
    return page->pcm[frame%per];
}
