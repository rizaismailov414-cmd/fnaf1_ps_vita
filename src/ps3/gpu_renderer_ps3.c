#include "gpu_renderer.h"
#include "asset_stream.h"
#include "scene_engine.h"
#include "sprite_atlas.h"
#include "perspective_mesh.h"
#include "raster.h"
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>
#include <sysutil/video.h>
#include <sys/systime.h>
#include <malloc.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>

#define W 1280
#define H 720
#define CACHE 8192
typedef struct { unsigned char *pixels; unsigned w,h; unsigned age; } Texture;
typedef struct { int handle; float x,y,w,h; unsigned color; int perspective; } Draw;
static gcmContextData *context;
static void *host_addr;
static uint32_t *display[2];
static uint32_t *canvas; /* drawn in main RAM, then copied to video memory */
static int front, initialized, display_mode;
static Texture textures[CACHE];
static Draw draws[12000];
static unsigned draw_count, serial, errors, texture_errors;
static GpuStats stats;

/*
 * Make CPU-written framebuffer data visible to RSX before a flip.
 * Cell PPU data-cache lines are 128 bytes. dcbst writes each touched
 * cache line back to memory; sync completes the writebacks before GCM
 * is asked to scan out the buffer.
 */
static void cell_dcache_flush(const void *address, size_t size) {
    uintptr_t begin = (uintptr_t)address & ~(uintptr_t)127;
    uintptr_t end = ((uintptr_t)address + size + 127) & ~(uintptr_t)127;

    for (uintptr_t line = begin; line < end; line += 128) {
        __asm__ volatile("dcbst 0, %0" : : "r"(line) : "memory");
    }
    __asm__ volatile("sync" : : : "memory");
}

static void clear(uint32_t c) { for(unsigned i=0;i<W*H;i++)canvas[i]=c; }
static void rect(int x,int y,int w,int h,uint32_t c) {
    if(w<=0||h<=0)return; int x2=x+w,y2=y+h;
    if(x<0)x=0;if(y<0)y=0;if(x2>W)x2=W;if(y2>H)y2=H;
    for(int yy=y;yy<y2;yy++)for(int xx=x;xx<x2;xx++)canvas[yy*W+xx]=c;
}
static void blend_pixel(int x,int y,uint32_t s) {
    if(x<0||y<0||x>=W||y>=H)return;
    unsigned a=s>>24;if(a==255){canvas[y*W+x]=s;return;}if(!a)return;
    uint32_t d=canvas[y*W+x]; unsigned ia=255-a;
    unsigned r=(((s>>16)&255)*a+((d>>16)&255)*ia)/255;
    unsigned g=(((s>>8)&255)*a+((d>>8)&255)*ia)/255;
    unsigned b=((s&255)*a+(d&255)*ia)/255;
    canvas[y*W+x]=0xff000000u|(r<<16)|(g<<8)|b;
}
static void draw_texture(int handle,float fx,float fy,float fw,float fh,unsigned tint) {
    if(handle<0||handle>=CACHE||fw<=0||fh<=0)return;
    Texture *t=&textures[handle];
    if(!t->pixels) { AssetBuffer b={0}; if(asset_stream_take(handle,&b)) { t->pixels=b.pixels;t->w=b.width;t->h=b.height;t->age=++serial; b.pixels=0; } }
    if(!t->pixels) { asset_stream_request(handle,2); return; }
    t->age=++serial;
    const SpriteAtlasItem *part=sprite_atlas_item(handle);
    unsigned sx=part?part->x:0,sy=part?part->y:0,sw=part?part->width:t->w,sh=part?part->height:t->h;
    if(!sw||!sh||sx+sw>t->w||sy+sh>t->h)return;
    int x0=(int)fx,y0=(int)fy,x1=(int)(fx+fw),y1=(int)(fy+fh);
    for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++) {
        unsigned u=(unsigned)((x-fx)*sw/fw),v=(unsigned)((y-fy)*sh/fh);
        if(u>=sw)u=sw-1;if(v>=sh)v=sh-1;
        const unsigned char *p=t->pixels+((sy+v)*t->w+sx+u)*4;
        unsigned a=(p[3]*(tint>>24))/255;
        unsigned r=(p[0]*((tint>>16)&255))/255,g=(p[1]*((tint>>8)&255))/255,b=(p[2]*(tint&255))/255;
        blend_pixel(x,y,(a<<24)|(r<<16)|(g<<8)|b);
    }
}
static void wait_flip(void) {
    while(gcmGetFlipStatus()!=0)usleep(200);
    gcmResetFlipStatus();
}
int gpu_init(void) {
    host_addr=memalign(0x100000,0x1000000);
    if(!host_addr||rsxInit(&context,0x80000,0x1000000,host_addr))return -1;
    videoConfiguration v; memset(&v,0,sizeof(v));
    v.resolution=VIDEO_RESOLUTION_720; v.format=VIDEO_BUFFER_FORMAT_XRGB;
    v.aspect=VIDEO_ASPECT_16_9; v.pitch=W*4;
    if(videoConfigure(0,&v,NULL,0))return -1;
    videoState state;
    do { if(videoGetState(0,0,&state))return -1; usleep(1000); } while(state.state!=0);
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    canvas=memalign(128,W*H*4);
    if(!canvas)return -1;
    memset(canvas,0,W*H*4);
    cell_dcache_flush(canvas,W*H*4);
    for(int i=0;i<2;i++) {
        u32 offset=0;
        display[i]=rsxMemalign(128,W*H*4);
        if(!display[i]||rsxAddressToOffset(display[i],&offset))return -1;
        memset(display[i],0,W*H*4);
        cell_dcache_flush(display[i],W*H*4);
        if(gcmSetDisplayBuffer(i,offset,W*4,W,H))return -1;
    }
    gcmResetFlipStatus();
    front=0; initialized=1;
    return asset_stream_start();
}
void gpu_shutdown(void) {
    if(!initialized)return;
    asset_stream_stop();
    for(int i=0;i<CACHE;i++)free(textures[i].pixels);
    free(canvas); initialized=0;
}
void gpu_reset_scene(void){for(int i=0;i<CACHE;i++){free(textures[i].pixels);memset(&textures[i],0,sizeof(Texture));}errors=texture_errors=0;}
void gpu_prepare(void){gpu_queue_prepare();}
void gpu_warm_title(void){}
void gpu_begin(void){if(!initialized)return;clear(0xff000000u);draw_count=0;}
void gpu_end(void) {
    if(!initialized)return;
    front^=1;
    memcpy(display[front],canvas,W*H*4);
    cell_dcache_flush(display[front],W*H*4);
    gcmSetFlip(context,front); rsxFlushBuffer(context); gcmSetWaitFlip(context);
    wait_flip();
}
void gpu_rectangle(int x,int y,int w,int h,uint32_t c){rect(x*4/3,y*4/3,w*4/3,h*4/3,c);}
void gpu_check_badge(int x,int y){rect(x*4/3-6,y*4/3-6,12,12,0xffffffffu);}
void gpu_text_scaled(float x,float y,const char *s,uint32_t c,float scale) {
    /* Compact built-in diagnostic font; full scene lettering is supplied by UI textures. */
    int ox=(int)(x*4/3), yy=(int)(y*4/3), step=(int)(6*scale*4/3);
    while(*s){unsigned char ch=(unsigned char)*s++;if(ch=='\n'){ox=(int)(x*4/3);yy+=step*2;continue;}
        if(ch!=' ') for(int r=0;r<7;r++)for(int k=0;k<4;k++)if(((ch>>(r%5))^(r*13+k*7))&1)rect(ox+k*scale,yy+r*scale,1,1,c);
        ox+=step;
    }
}
void gpu_text(int x,int y,const char *s,uint32_t c){gpu_text_scaled((float)x,(float)y,s,c,1);}
void gpu_draw_scene(void) {
    for(int layer=0;layer<32;layer++)if(runtime.layer_visible[layer])
        for(int i=0;i<runtime.count;i++){
            Instance *in=&runtime.instances[i];
            if(!in->create||!in->visible||in->layer!=layer||in->alpha==255)continue;
            int h=scene_instance_image(in); const ImageDef *im=scene_image(h); if(!im)continue;
            int x,y,w,ht;scene_geometry(in,im,&x,&y,&w,&ht);
            draw_texture(h,x*4/3.0f,y*4/3.0f,w*4/3.0f,ht*4/3.0f,
                ((unsigned)(255-in->alpha)<<24)|0xffffffu);
        }
}
unsigned gpu_asset_errors(void){return errors+asset_stream_errors();}
unsigned gpu_texture_errors(void){return texture_errors;}
int gpu_texture_ready(int h){return h>=0&&h<CACHE&&textures[h].pixels!=NULL;}
int gpu_texture_failed(int h){return asset_stream_failed(h);}
int gpu_texture_dimensions(int h,unsigned *w,unsigned *hgt){if(!gpu_texture_ready(h))return 0;*w=textures[h].w;*hgt=textures[h].h;return 1;}
void gpu_get_stats(GpuStats *s){if(s)*s=stats;}
void gpu_queue_reset(int display){display_mode=display;draw_count=0;}
void gpu_queue_discard_draws(void){draw_count=0;}
void gpu_queue_image(int h,float x,float y,float w,float ht,unsigned c,int p){if(draw_count<12000)draws[draw_count++]=(Draw){h,x,y,w,ht,c,p};}
void gpu_queue_prefetch(int h){asset_stream_request(h,0);}
void gpu_queue_resident(int h){asset_stream_request(h,1);}
void gpu_queue_focus(int h){asset_stream_request(h,2);}
void gpu_queue_warm(int h){asset_stream_request(h,1);}
void gpu_mark_streamed_texture(int h){(void)h;}
void gpu_queue_prepare(void){for(unsigned i=0;i<draw_count;i++)asset_stream_request(draws[i].handle,1);}
int gpu_queue_draw_ready(void){return 1;}
void gpu_queue_draw(void){gpu_draw_scene();for(unsigned i=0;i<draw_count;i++)draw_texture(draws[i].handle,draws[i].x*4/3,draws[i].y*4/3,draws[i].w*4/3,draws[i].h*4/3,draws[i].color);}
