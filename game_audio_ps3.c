#include "game_audio.h"
#include "menu_audio.h"
#include "audio_cache.h"
#include "audio_mix.h"
#include "data_files.h"
#include <audio/audio.h>
#include <vorbis/vorbisfile.h>
#include <sys/ppu_thread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIX_FRAMES 1024
#define CHANNELS 8
typedef struct { int16_t *pcm; unsigned frames,pos; int loop,volume,active,started; } Voice;
static Voice voices[CHANNELS];
static int16_t mixbuf[MIX_FRAMES*2];
static sys_ppu_thread_t audio_thread;
static atomic_int running, master_volume=100, paused, music_enabled=1, audio_errors;
static int audio_port=-1;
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
    int bitstream;long n;
    while((n=ov_read(&vf,(char*)mixbuf,sizeof(mixbuf),0,2,1,&bitstream))>0){
        unsigned samples=(unsigned)n/2;
        if(used+samples>cap){cap=(used+samples)*2;int16_t *p=realloc(pcm,cap*2);if(!p){free(pcm);ov_clear(&vf);return -1;}pcm=p;}
        memcpy(pcm+used,mixbuf,samples*2);used+=samples;
    }
    ov_clear(&vf);
    if(!used){free(pcm);return -1;}
    if(info->channels==1){for(int i=(int)used-1;i>=0;i--){pcm[i*2]=pcm[i];pcm[i*2+1]=pcm[i];}used*=2;}
    *out=pcm;*frames=used/2;return 0;
}
static void audio_worker(uint64_t arg) {
    (void)arg;
    while(atomic_load(&running)){
        memset(mixbuf,0,sizeof(mixbuf));
        if(!atomic_load(&paused)&&atomic_load(&music_enabled)){
            for(int c=0;c<CHANNELS;c++){Voice *v=&voices[c];if(!v->active)continue;
                for(unsigned i=0;i<MIX_FRAMES;i++){
                    if(v->pos>=v->frames){if(v->loop)v->pos=0;else{v->active=0;break;}}
                    int vol=v->volume*atomic_load(&master_volume)/100;
                    mixbuf[i*2]+=(int16_t)((int32_t)v->pcm[v->pos*2]*vol/100);
                    mixbuf[i*2+1]+=(int16_t)((int32_t)v->pcm[v->pos*2+1]*vol/100);v->pos++;
                }
            }
        }
        for(unsigned i=0;i<MIX_FRAMES*2;i++){if(mixbuf[i]>32767)mixbuf[i]=32767;if(mixbuf[i]<-32768)mixbuf[i]=-32768;}
        if(audio_port>=0)audioPortWrite(audio_port,mixbuf);
        sys_ppu_thread_usleep(1000);
    }
    sys_ppu_thread_exit(0);
}
int game_audio_start(void) {
    if(audioInit())return -1;
    audioPortParam params;
    memset(&params, 0, sizeof(params));
    params.numChannels = AUDIO_PORT_2CH;
    params.numBlocks = AUDIO_BLOCK_8;
    params.attrib = 0;
    params.level = 1.0f;
    if(audioPortOpen(&params, &audio_port) < 0) {
        audio_port = -1;
        atomic_fetch_add(&audio_errors,1);
        return -1;
    }
    audioPortStart(audio_port);
    atomic_store(&running,1);
    if(sys_ppu_thread_create(&audio_thread,audio_worker,0,1000,64*1024,SYS_PPU_THREAD_CREATE_JOINABLE,"FNAF audio"))return -1;
    return 0;
}
void game_audio_stop(void) {
    atomic_store(&running,0);
    if(audio_thread){uint64_t v;sys_ppu_thread_join(audio_thread,&v);audio_thread=0;}
    for(int i=0;i<CHANNELS;i++)clear_voice(&voices[i]);
    if(audio_port>=0){audioPortClose(audio_port);audio_port=-1;}
    audioQuit();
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
    }
    clear_voice(&voices[channel]);voices[channel]=(Voice){pcm,frames,0,loop,volume,1,1};
}
void game_audio_settings(int volume,int is_paused,int music){atomic_store(&master_volume,volume);atomic_store(&paused,is_paused);atomic_store(&music_enabled,music);}
void game_audio_preload_gameplay(int night_loading){(void)night_loading;}
unsigned game_audio_position(int channel){return channel>=0&&channel<CHANNELS?voices[channel].pos*1000/44100:0;}
int game_audio_started(int channel){return channel>=0&&channel<CHANNELS&&voices[channel].started;}
int game_audio_finished(int channel){return channel<0||channel>=CHANNELS||!voices[channel].active;}
int game_audio_errors(void){return atomic_load(&audio_errors);}
int game_audio_ready(void){return audio_port>=0;}
int game_audio_title_ready(void){return audio_port>=0;}
int menu_audio_start(void){return game_audio_ready()?0:game_audio_start();}
void menu_audio_click(void){}
void menu_audio_mute(int mute){menu_mute=mute;}
int menu_audio_status(void){return game_audio_ready();}
void menu_audio_stop(void){}
