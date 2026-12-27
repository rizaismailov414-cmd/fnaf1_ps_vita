#include "asset_stream.h"
#include "data_files.h"
#include <ppu_thread.h>
#include <sys/time.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "generated_subtitle_pack.h"
#include "scare_animation.h"
#include "camera_noise.h"
#include "caption_index.h"

enum { EMPTY, LOW, HIGH, FOREGROUND, READING, READY, CLAIMED, FAILED };
typedef struct { atomic_int state; atomic_uint order; AssetBuffer buffer; } Slot;
static Slot slots[ASSET_SLOTS];
static sys_ppu_thread_t worker_thread;
static atomic_int running, failed_handle = -1;
static atomic_uint serial, ram_bytes, errors, read_us, jobs;
static int captions_loaded;
enum { CAPTION_COUNT = sizeof(packed_subtitles)/sizeof(*packed_subtitles) };
static CaptionEntry captions[CAPTION_COUNT];

static uint64_t clock_us(void) {
    struct timeval tv; gettimeofday(&tv, 0);
    return (uint64_t)tv.tv_sec*1000000u + tv.tv_usec;
}
static int oldest(int state) {
    int found=-1; unsigned order=0;
    for (int i=0;i<ASSET_SLOTS;i++)
        if (atomic_load(&slots[i].state)==state) {
            unsigned n=atomic_load(&slots[i].order);
            if(found<0 || n<order) { found=i; order=n; }
        }
    return found;
}
static int reserve_ram(unsigned bytes) {
    while (atomic_load(&ram_bytes)+bytes>ASSET_RAM_LIMIT) {
        int i=oldest(READY); if(i<0) return -1;
        int expected=READY;
        if(!atomic_compare_exchange_strong(&slots[i].state,&expected,CLAIMED)) continue;
        free(slots[i].buffer.pixels);
        atomic_fetch_sub(&ram_bytes,slots[i].buffer.bytes);
        memset(&slots[i].buffer,0,sizeof(AssetBuffer));
        atomic_store(&slots[i].state,EMPTY);
    }
    return 0;
}
static int load_caption_index(void) {
    if(captions_loaded) return 0;
    unsigned bytes=12+CAPTION_COUNT*12;
    unsigned char *raw=malloc(bytes); if(!raw) return -1;
    FILE *f=fopen(FNAF_DATA_ROOT "ui/subtitles.idx","rb");
    int ok=f && fread(raw,1,bytes,f)==bytes &&
        !caption_index_decode(raw,bytes,captions,CAPTION_COUNT);
    if(f) fclose(f); free(raw);
    if(ok) captions_loaded=1;
    return ok?0:-1;
}
static int read_caption(int index, AssetBuffer *b) {
    if(load_caption_index()) return -1;
    const CaptionEntry *c=&captions[index];
    b->width=c->width; b->height=c->height; b->bytes=b->width*b->height*4;
    if(!b->width || !b->height || b->bytes>ASSET_RAM_LIMIT || reserve_ram(b->bytes)) return -1;
    unsigned char *compressed=malloc(c->size), *mask=malloc(b->width*b->height);
    b->pixels=malloc(b->bytes);
    if(!compressed||!mask||!b->pixels) { free(compressed); free(mask); free(b->pixels); b->pixels=0; return -1; }
    FILE *f=fopen(FNAF_DATA_ROOT "ui/subtitles.pack","rb");
    uLongf len=b->width*b->height;
    int ok=f && !fseek(f,(long)c->offset,SEEK_SET) &&
        fread(compressed,1,c->size,f)==c->size &&
        uncompress(mask,&len,compressed,c->size)==Z_OK && len==b->width*b->height;
    if(f) fclose(f);
    if(ok) for(unsigned i=0;i<len;i++) {
        unsigned a=223+(32u*mask[i]+127)/255;
        unsigned char v=(unsigned char)((mask[i]*255u+a/2)/a);
        b->pixels[i*4]=b->pixels[i*4+1]=b->pixels[i*4+2]=v;
        b->pixels[i*4+3]=(unsigned char)a;
    }
    free(compressed); free(mask);
    if(!ok) { free(b->pixels); b->pixels=0; return -1; }
    return 0;
}
static int read_asset(int handle, AssetBuffer *b) {
    if(handle>=1024 && (unsigned)(handle-1024)<CAPTION_COUNT)
        return read_caption(handle-1024,b);
    char path[128];
    if(handle>=7000) snprintf(path,sizeof(path),FNAF_DATA_ROOT "ui/%04d.rgba",handle);
    else snprintf(path,sizeof(path),FNAF_DATA_ROOT "%s/%04d.rgba",handle>=1024?"subtitles":"sprites",handle);
    FILE *f=fopen(path,"rb"); if(!f) return -1;
    unsigned char h[12];
    if(fread(h,1,12,f)!=12 || memcmp(h,"FSPI",4)) { fclose(f); return -1; }
    unsigned w=h[4]|h[5]<<8, ht=h[6]|h[7]<<8;
    if(!w||w>4096||!ht||ht>2048||w*ht>ASSET_RAM_LIMIT/4) { fclose(f); return -1; }
    b->width=w; b->height=ht; b->bytes=w*ht*4;
    if(reserve_ram(b->bytes)) { fclose(f); return -1; }
    b->pixels=malloc(b->bytes);
    int ok=b->pixels && fread(b->pixels,1,b->bytes,f)==b->bytes;
    fclose(f);
    if(!ok) { free(b->pixels); b->pixels=0; return -1; }
    return 0;
}
static int process_one(void) {
    int i=oldest(FOREGROUND); if(i<0)i=oldest(HIGH); if(i<0)i=oldest(LOW);
    if(i<0)return 0;
    int expected=atomic_load(&slots[i].state);
    if(!atomic_compare_exchange_strong(&slots[i].state,&expected,READING))return 1;
    uint64_t t=clock_us(); AssetBuffer b={0}; int rc=read_asset(i,&b);
    atomic_store(&read_us,(unsigned)(clock_us()-t));
    if(rc) { atomic_store(&failed_handle,i); atomic_fetch_add(&errors,1); atomic_store(&slots[i].state,FAILED); }
    else { slots[i].buffer=b; atomic_fetch_add(&ram_bytes,b.bytes); atomic_store(&slots[i].state,READY); }
    atomic_fetch_sub(&jobs,1); return 1;
}
static void worker(uint64_t arg) {
    (void)arg;
    while(atomic_load(&running)) { if(!process_one()) sys_ppu_thread_usleep(2000); }
    sys_ppu_thread_exit(0);
}
int asset_stream_start(void) {
    if(atomic_load(&running))return 0;
    atomic_store(&running,1);
    if(sys_ppu_thread_create(&worker_thread,worker,0,1000,64*1024,
        SYS_PPU_THREAD_CREATE_JOINABLE,"FNAF asset reader")) { atomic_store(&running,0); return -1; }
    return 0;
}
void asset_stream_stop(void) {
    atomic_store(&running,0);
    if(worker_thread) { uint64_t v; sys_ppu_thread_join(worker_thread,&v); worker_thread=0; }
    for(int i=0;i<ASSET_SLOTS;i++) { free(slots[i].buffer.pixels); memset(&slots[i].buffer,0,sizeof(AssetBuffer)); atomic_store(&slots[i].state,EMPTY); }
    atomic_store(&ram_bytes,0); atomic_store(&jobs,0); atomic_store(&errors,0);
    atomic_store(&failed_handle,-1); captions_loaded=0;
}
void asset_stream_request(int h,int urgent) {
    if(h<0||h>=ASSET_SLOTS)return;
    int state=atomic_load(&slots[h].state), target=urgent>1?FOREGROUND:urgent?HIGH:LOW;
    if(state==EMPTY) { atomic_store(&slots[h].order,atomic_fetch_add(&serial,1)); atomic_fetch_add(&jobs,1);
        int e=EMPTY; if(!atomic_compare_exchange_strong(&slots[h].state,&e,target)) atomic_fetch_sub(&jobs,1); }
    else if((state==LOW||state==HIGH)&&target>state) { int e=state; atomic_compare_exchange_strong(&slots[h].state,&e,target); }
}
void asset_stream_retain_requests(const unsigned char wanted[ASSET_SLOTS]) {
    for(int i=0;i<ASSET_SLOTS;i++) { int s=atomic_load(&slots[i].state); if(s<LOW||s>FOREGROUND)continue;
        int t=!wanted[i]?EMPTY:wanted[i]==4?FOREGROUND:wanted[i]==2?HIGH:LOW;
        if(t!=s) { int e=s; if(atomic_compare_exchange_strong(&slots[i].state,&e,t)&&t==EMPTY)atomic_fetch_sub(&jobs,1); }
    }
}
int asset_stream_take(int h,AssetBuffer *b) {
    if(h<0||h>=ASSET_SLOTS)return 0; int e=READY;
    if(!atomic_compare_exchange_strong(&slots[h].state,&e,CLAIMED))return 0;
    *b=slots[h].buffer; memset(&slots[h].buffer,0,sizeof(AssetBuffer));
    atomic_fetch_sub(&ram_bytes,b->bytes); atomic_store(&slots[h].state,EMPTY); return 1;
}
void asset_stream_release(AssetBuffer *b) { free(b->pixels); memset(b,0,sizeof(*b)); }
unsigned asset_stream_pending(void){return atomic_load(&jobs);}
unsigned asset_stream_errors(void){return atomic_load(&errors);}
int asset_stream_failed_handle(void){return atomic_load(&failed_handle);}
int asset_stream_failed(int h){return h>=0&&h<ASSET_SLOTS&&atomic_load(&slots[h].state)==FAILED;}
unsigned asset_stream_read_us(void){return atomic_load(&read_us);}
