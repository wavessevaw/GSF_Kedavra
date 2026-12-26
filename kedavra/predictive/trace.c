// SPDX-License-Identifier: GPL-3.0-or-later
// Offline Vulkan presentation replay, all submissions complete before next slot.
// stdin: ONLY real 800p frames. stdout: generated RGBA. stderr: schedule and costs.
#define KFG_TRACE
#include "replay.c"
extern int step_at(int,unsigned,unsigned,int,int,int,int,int,float *,float *,int *,int *,int *);
extern float intent_at(int,int,int,char,float,int,const float *,const float *);
int main(int argc, char **argv){
    if(argc<7)return 2;
    kfg_vk v; engine e;
    if(kfg_vk_init(&v,argv[1],0)||!v.timestamps||engine_init(&e,&v,WIDTH,HEIGHT,VK_FORMAT_R8G8B8A8_UNORM))return 3;
    // With KFG_REPLAY_PRESENT=1 stdout additionally contains the
    // display-only filtered endpoints (E lines). Source inputs stay raw.
    const char *present=getenv("KFG_REPLAY_PRESENT");
    int display=present && present[0]=='1';
    const char *path=getenv("KFG_REPLAY_PAD");
    FILE *axes=path?fopen(path,"r"):NULL;
    if(path&&!axes)return 8;
    unsigned cap=atoi(argv[2]), count=0;
    int end=atoi(argv[argc-1]);
    float st[KFG_STATS_WIDTH*4]={0};
    int valid=0, prev=0,last=0;
    for(int tick=0;tick<=end;tick++){
        int arrival=count+3<(unsigned)argc && tick==atoi(argv[3+count]);
        if(arrival)++count;
        if(!count)return 4;
        unsigned b=(count-1)%KFG_RING,a=(b+KFG_RING-1)%KFG_RING;
        float ph,ratio;
        int analyze,delay,slow;
        int turn=isfinite(st[20])&&isfinite(st[21])&&fmaxf(fabsf(st[20]),fabsf(st[21]))>=2.f;
        int mode=step_at(tick,cap,count,arrival,valid,st[0]==1,st[3]==0,turn,&ph,&ratio,&analyze,&delay,&slow);
        if(arrival && (fread(pixels,1,BYTES,stdin)!=BYTES||kfg_vk_upload_rgba8(&v,&e.color[b],pixels)))return 5;
        float adjustment=0;
        if(axes){
            float pad[6];
            for(int i=0;i<6;i++)if(fscanf(axes,"%f",&pad[i])!=1)return 9;
            adjustment=intent_at(tick,last,prev,mode,ph,valid,st,pad);
            fprintf(stderr,"ADJUST %d %c %.6f\n",tick,mode,adjustment);
        }
        int expose=display && valid && prev>=2 && prev<=5 && turn && !st[0] && st[3]>0 &&
            fmaxf(fabsf(st[6]),fabsf(st[7]))>=8.f*prev;
        kfg_plan p;
        double warp=0,an=0;
        if(mode=='B'||mode=='S'||mode=='P'){
            if(mode=='B')kfg_bridge_output(&p,WIDTH,HEIGHT,a,b,ph,ratio,KFG_TRANSFER_SDR);
            if(mode=='S')kfg_settle_output(&p,WIDTH,HEIGHT,a,b,ph,KFG_TRANSFER_SDR);
            if(mode=='P'){
                kfg_predict_output(&p,WIDTH,HEIGHT,a,b,ph,KFG_TRANSFER_SDR);
                p.pass[0].params.lambda=ratio;
            }
            if(slow)p.pass[p.n-1].params.flags|=KFG_FLAG_LONG_PAIR;
            p.pass[p.n-1].params.cut_threshold=adjustment;
            int span=arrival?tick-last:prev;
            if(expose && span>=2)p.pass[p.n-1].params.radius=span;
            warp=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            emit();
        }
        if(expose && ((mode=='N' && !arrival) || mode=='C')){
            unsigned real=mode=='C'?a:b;
            kfg_expose_output(&p,WIDTH,HEIGHT,(real+KFG_RING-1)%KFG_RING,real,prev,KFG_TRANSFER_SDR);
            warp=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            fprintf(stderr,"E %d\n",tick);
            emit();
        }
        if(arrival){
            kfg_tuning tune=kfg_default_tuning();
            int seed=analyze&&valid&&!st[0]?(int)a:-1;
            if(seed>=0)tune.camera_ratio=kfg_camera_ratio(11111111ull*prev,11111111ull*(tick-last));
            kfg_predict_analyze(&p,WIDTH,HEIGHT,analyze?a:b,b,analyze,seed,&tune);
            an=ms(&e,&p);
            valid=analyze;
            if(analyze&&kfg_vk_download_rgba16f(&v,&e.stats[b],st))return 7;
            prev=tick-last;last=tick;
        }
        fprintf(stderr,"T %d %u %c %d %.5f %.3f %.3f %.2f %.2f %.2f %.2f %.3f %.3f\n",tick,count-1,mode,delay,ph,an,warp,st[6],st[7],st[20],st[21],st[2],st[3]);
    }
    if(axes)fclose(axes);
    engine_destroy(&e);kfg_vk_destroy(&v);return 0;
}
