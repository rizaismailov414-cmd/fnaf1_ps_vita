#include "game_audio.h"
#include "menu_audio.h"
#include "audio_cache.h"
#include "audio_mix.h"
#include "data_files.h"
#include <audio/audio.h>
#include <vorbis/vorbisfile.h>
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCKS 8
#define CHANNELS 8
typedef struct { int16_t *pcm; unsigned frames,pos; int loop,volume,active,started; unsigned frac; } Voice;
static Voice voices[CHANNELS];
static sys_ppu_thread_t audio_thread;
static sys_mutex_t voice_lock;
static atomic_int running, master_volume=100, paused, music_enabled=1, audio_errors;
static u32 audio_port;
static int port_open;
static audioPortConfig config;
static uint32_t menu_click_cursor;
static int menu_mute;
static AudioCache cache;

static void clear_voice(Voice *v){free(v->pcm);memset(v,0,sizeof(*v));}
static int decode_ogg(const char *path,int16_t **out,unsigned *frames) {
    FILE *f=fopen(path,"rb");if(!f)return -1;
    OggVorbis_File vf;if(ov_open(f,&vf,NULL,0)<0){fclose(f);return -1;}
    vorbis_info *info=ov_info(&vf,-1);
    if(!info||info->channels<1||info->channels>2||info->rate!=44100){ov_clear(&vf);return -1;}
    int16_t *pcm=NULL;unsigned used=0,cap=44100*2;pcm=malloc(cap*2*sizeof(int16_t));
    if(!pcm){ov_clear(&vf);return -1;}
    int bitstream;long n;char chunk[4096];
    while((n=ov_read(&vf,chunk,sizeof(chunk),1 /* big endian */,2,1,&bitstream))>0){
        unsigned samples=(unsigned)n/2;
        if(used+samples>cap){cap=(used+samples)*2;int16_t *p=realloc(pcm,cap*2);if(!p){free(pcm);ov_clear(&vf);return -1;}pcm=p;}
        memcpy(pcm+used,chunk,samples*2);used+=samples;
    }
    ov_clear(&vf);
    if(!used){free(pcm);return -1;}
    if(info->channels==1){for(int i=(int)used-1;i>=0;i--){pcm[i*2]=pcm[i];pcm[i*2+1]=pcm[i];}used*=2;}
    *out=pcm;*frames=used/2;return 0;
}
/* The port takes 48 kHz float blocks from a ring buffer; assets are 44.1 kHz. */
static void mix_block(float *out) {
    memset(out,0,AUDIO_BLOCK_SAMPLES*2*sizeof(float));
    if(atomic_load(&paused)||!atomic_load(&music_enabled))return;
    for(int c=0;c<CHANNELS;c++){Voice *v=&voices[c];if(!v->active)continue;
        float vol=v->volume*atomic_load(&master_volume)/(100.0f*100.0f*32768.0f);
        for(unsigned i=0;i<AUDIO_BLOCK_SAMPLES;i++){
            if(v->pos>=v->frames){if(v->loop)v->pos=0;else{v->active=0;break;}}
            out[i*2]+=v->pcm[v->pos*2]*vol;
            out[i*2+1]+=v->pcm[v->pos*2+1]*vol;
            v->frac+=44100;
            if(v->frac>=48000){v->frac-=48000;v->pos++;}
        }
    }
}
static void audio_worker(void *arg) {
    (void)arg;
    float *ring=(float*)(u64)config.audioDataStart;
    volatile u64 *read_index=(u64*)(u64)config.readIndex;
    unsigned next=1;
    while(atomic_load(&running)){
        if(next==*read_index){sysUsleep(1000);continue;}
        sysMutexLock(voice_lock,0);
        mix_block(ring+next*AUDIO_BLOCK_SAMPLES*2);
        sysMutexUnlock(voice_lock);
        next=(next+1)%BLOCKS;
    }
    sysThreadExit(0);
}
int game_audio_start(void) {
    if(port_open)return 0;
    if(audioInit())return -1;
    audioPortParam params;
    memset(&params,0,sizeof(params));
    params.numChannels=AUDIO_PORT_2CH;
    params.numBlocks=AUDIO_BLOCK_8;
    sys_mutex_attr_t attr;
    sysMutexAttrInitialize(attr);
    if(sysMutexCreate(&voice_lock,&attr)||audioPortOpen(&params,&audio_port)||
       audioGetPortConfig(audio_port,&config)) {
        atomic_fetch_add(&audio_errors,1);return -1;
    }
    port_open=1;
    audioPortStart(audio_port);
    atomic_store(&running,1);
    if(sysThreadCreate(&audio_thread,audio_worker,0,100,64*1024,THREAD_JOINABLE,"FNAF audio"))return -1;
    return 0;
}
void game_audio_stop(void) {
    atomic_store(&running,0);
    if(audio_thread){u64 v;sysThreadJoin(audio_thread,&v);audio_thread=0;}
    for(int i=0;i<CHANNELS;i++)clear_voice(&voices[i]);
    if(port_open){audioPortStop(audio_port);audioPortClose(audio_port);audioQuit();
        sysMutexDestroy(voice_lock);port_open=0;}
}
void game_audio_play(int id,int channel,int loop,int volume) {
    if(channel<0||channel>=CHANNELS||id<0||id>=AUDIO_ASSETS)return;
    char path[128];snprintf(path,sizeof(path),FNAF_DATA_ROOT "audio/s%04d.ogg",id);
    int16_t *pcm=NULL;unsigned frames=0;
    if(decode_ogg(path,&pcm,&frames)){snprintf(path,sizeof(path),FNAF_DATA_ROOT "audio/s%04d.wav",id);
        FILE *f=fopen(path,"rb");if(!f){atomic_fetch_add(&audio_errors,1);return;}
        fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,44,SEEK_SET);
        if(n<=44||n>32*1024*1024){fclose(f);return;}frames=(unsigned)(n-44)/4;pcm=malloc(frames*4);
        if(!pcm||fread(pcm,4,frames,f)!=frames){free(pcm);fclose(f);return;}fclose(f);
        /* WAV samples are little endian */
        for(unsigned i=0;i<frames*2;i++)pcm[i]=(int16_t)__builtin_bswap16((uint16_t)pcm[i]);
    }
    if(!port_open){free(pcm);return;}
    sysMutexLock(voice_lock,0);
    clear_voice(&voices[channel]);voices[channel]=(Voice){pcm,frames,0,loop,volume,1,1,0};
    sysMutexUnlock(voice_lock);
}
void game_audio_settings(int volume,int is_paused,int music){atomic_store(&master_volume,volume);atomic_store(&paused,is_paused);atomic_store(&music_enabled,music);}
void game_audio_preload_gameplay(int night_loading){(void)night_loading;}
unsigned game_audio_position(int channel){return channel>=0&&channel<CHANNELS?voices[channel].pos*1000/44100:0;}
int game_audio_started(int channel){return channel>=0&&channel<CHANNELS&&voices[channel].started;}
int game_audio_finished(int channel){return channel<0||channel>=CHANNELS||!voices[channel].active;}
int game_audio_errors(void){return atomic_load(&audio_errors);}
int game_audio_ready(void){return port_open;}
int game_audio_title_ready(void){return port_open;}
int menu_audio_start(void){return game_audio_ready()?0:game_audio_start();}
void menu_audio_click(void){}
void menu_audio_mute(int mute){menu_mute=mute;}
int menu_audio_status(void){return game_audio_ready();}
void menu_audio_stop(void){}
