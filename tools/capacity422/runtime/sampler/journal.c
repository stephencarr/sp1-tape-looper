#include "journal.h"
#include <string.h>

enum { CHECKSUM=248, COMMIT=252 };
typedef union { uint8_t bytes[FH_RECORD_BYTES]; uint32_t aligned[64]; } record;
static const uint8_t signature[4]={'H','D','S',1}, finished[4]={'D','O','N','E'};
_Static_assert(sizeof(fh_patch)==169,"Version the record before changing the patch format");
static uint32_t get32(const uint8_t *p)
{
    return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static void set32(uint8_t *p,uint32_t v)
{
    for(unsigned i=0;i<4;i++)p[i]=v>>(8*i);
}
static uint32_t crc(const uint8_t *p,unsigned n)
{
    uint32_t v=UINT32_MAX;
    while(n--){
        v^=*p++;
        for(unsigned i=0;i<8;i++)v=(v>>1)^(0xedb88320u&-(v&1));
    }
    return ~v;
}
static bool valid(const record *r)
{
    return !memcmp(r->bytes,signature,4) && !memcmp(r->bytes+COMMIT,finished,4) &&
           get32(r->bytes+CHECKSUM)==crc(r->bytes,CHECKSUM);
}
static bool blank(const record *r)
{
    for(unsigned i=0;i<FH_RECORD_BYTES/4;i++)if(r->aligned[i]!=UINT32_MAX)return false;
    return true;
}

bool fh_restore(const fh_flash *f,fh_journal *j,fh_settings *out)
{
    *j=(fh_journal){0};
    record r;
    for(unsigned i=0;i<FH_RECORDS;i++){
        if(!f->read(i*FH_RECORD_BYTES,&r,sizeof(r)))return false;
        if(!valid(&r))continue;
        uint32_t seq=get32(r.bytes+4);
        if(j->found && (int32_t)(seq-j->sequence)<=0)continue;
        fh_patch p;
        memcpy(&p,r.bytes+40,sizeof(p));
        bool supported=p.volume<=15;
        for(unsigned t=0;t<4;t++) for(unsigned h=0;h<4;h++)
            supported &= p.track[t].head[h].enabled<=1 && p.track[t].fx[h].kind<=FH_WOBBLE;
        if(!supported)continue;
        *j=(fh_journal){i,seq,true};out->patch=p;
        for(unsigned t=0;t<4;t++){out->node[t]=get32(r.bytes+8+t*4);out->audio[t]=get32(r.bytes+24+t*4);}
    }
    return true;
}

bool fh_store(const fh_flash *f,fh_journal *j,const fh_settings *src)
{
    unsigned i=j->found ? (j->record+1)%FH_RECORDS : 0;
    record r;
    /* Skip torn records. On rotation the other page keeps the last good
     * record until the checksum and final commit word have both verified. */
    for(unsigned tries=0;tries<FH_RECORDS;tries++,i=(i+1)%FH_RECORDS){
        unsigned offset=i*FH_RECORD_BYTES;
        if(!f->read(offset,&r,sizeof(r)))return false;
        if(blank(&r))break;
        if(offset%FH_PAGE_BYTES==0 && j->found && i/16!=j->record/16){
            if(!f->erase(offset))return false;
            break;
        }
        if(tries+1==FH_RECORDS)return false;
    }
    unsigned offset=i*FH_RECORD_BYTES;
    memset(&r,0,sizeof(r));memcpy(r.bytes,signature,4);set32(r.bytes+4,j->sequence+1);
    for(unsigned t=0;t<4;t++){set32(r.bytes+8+t*4,src->node[t]);set32(r.bytes+24+t*4,src->audio[t]);}
    memcpy(r.bytes+40,&src->patch,sizeof(src->patch));set32(r.bytes+CHECKSUM,crc(r.bytes,CHECKSUM));
    memcpy(r.bytes+COMMIT,finished,4);
    record verify;
    if(!f->write(offset,&r,COMMIT) || !f->write(offset+COMMIT,r.bytes+COMMIT,4) ||
       !f->read(offset,&verify,sizeof(verify)) || memcmp(&verify,&r,sizeof(r)))return false;
    *j=(fh_journal){i,j->sequence+1,true};
    return true;
}
