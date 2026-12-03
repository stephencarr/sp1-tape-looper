#ifndef FH_JOURNAL_H
#define FH_JOURNAL_H
#include "sampler.h"
enum { FH_RECORD_BYTES=256, FH_PAGE_BYTES=4096, FH_RECORDS=32 };
typedef struct { fh_patch patch; uint32_t node[4], audio[4]; } fh_settings;
typedef struct {
    bool (*read)(unsigned offset,void *data,unsigned n);
    bool (*write)(unsigned offset,const void *data,unsigned n);
    bool (*erase)(unsigned offset);
} fh_flash;
typedef struct { unsigned record; uint32_t sequence; bool found; } fh_journal;
bool fh_restore(const fh_flash *,fh_journal *,fh_settings *);
bool fh_store(const fh_flash *,fh_journal *,const fh_settings *);
#endif
