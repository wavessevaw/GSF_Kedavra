// SPDX-License-Identifier: GPL-3.0-or-later
// Offline Vulkan presentation replay, all submissions complete before next slot.
// stdin: ONLY real 800p frames. stdout: generated RGBA. stderr: schedule and costs.
#define KFG_TRACE
#include "replay.c"
extern int apply_exposure(void);
extern float analysis_ratio(float);
extern int fractional(void);
extern int reassess(void);
extern int pause_canopy(void);
extern float late_at(int);
extern int shutter_ticks(int);
extern int turn_clock(unsigned);
extern float set_timing(float,float*,float*);
extern int step_at(int,unsigned,unsigned,int,int,int,int,int,const float *,float *,float *,int *,int *,int *);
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
    unsigned hz=getenv("KFG_REPLAY_HZ")?atoi(getenv("KFG_REPLAY_HZ")):90;
    if(hz<30 || hz>240)return 2;
    const uint64_t dt=1000000000ull/hz;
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
        int turn=turn_clock(cap)&&isfinite(st[20])&&isfinite(st[21])&&fmaxf(fabsf(st[20]),fabsf(st[21]))>=2.f;
        int mode=step_at(tick,cap,count,arrival,valid,st[0]==1,st[3]==0,turn,st,&ph,&ratio,&analyze,&delay,&slow);
        if(arrival && (fread(pixels,1,BYTES,stdin)!=BYTES||kfg_vk_upload_rgba8(&v,&e.color[b],pixels)))return 5;
        float adjustment=0;
        if(axes){
            float pad[6];
            for(int i=0;i<6;i++)if(fscanf(axes,"%f",&pad[i])!=1)return 9;
            adjustment=intent_at(tick,last,prev,mode,ph,valid,st,pad);
        }
        adjustment=set_timing(adjustment,&ph,&ratio);
        if(axes)fprintf(stderr,"ADJUST %d %c %.9g\n",tick,mode,adjustment);
        int expose=hz!=60 && display && valid && prev>=2 && prev<=5 && turn && !st[0] && st[3]>0 &&
            fmaxf(fabsf(st[6]),fabsf(st[7]))>=8.f*prev;
        kfg_plan p;
        double warp=0,an=0;
        float camera=axes ? late_at(tick):0.f;
        if(fractional())expose=display && apply_exposure();
        if(!expose)camera=0;
        if(camera>0)fprintf(stderr,"LEAD %d %.6f\n",tick,camera);
        kfg_plan flow;
        if(arrival){
            kfg_tuning tune=kfg_default_tuning();
            int seed=analyze&&valid&&!st[0]?(int)a:-1;
            if(seed>=0)tune.camera_ratio=kfg_camera_ratio(dt*prev,dt*(tick-last));
            tune.camera_ratio=analysis_ratio(tune.camera_ratio);
            if(hz==60){
                kfg_interpolate_analyze(&flow,WIDTH,HEIGHT,analyze?a:b,b,(b+1)%KFG_RING,analyze,seed,&tune);
                if(mode=='B'){
                    warp=ms(&e,&flow);
                    flow.n=0;
                }
            }else kfg_predict_analyze(&flow,WIDTH,HEIGHT,analyze?a:b,b,analyze,seed,&tune);
            if(hz!=60 && analyze && getenv("KFG_REPLAY_NO_ORACLE"))
                flow.pass[flow.n-2].params.flags&=~KFG_FLAG_ORACLE;
            if(reassess()){
                if(mode!='B'||!analyze||!(ph>0 && ph<1))return 10;
                --flow.n;
                warp=ms(&e,&flow);
                flow.pass[0]=flow.pass[flow.n];
                flow.n=1;
                fprintf(stderr,"CURRENT %d\n",tick);
            }
        }
        if(mode=='B'||mode=='S'||mode=='P'){
            if(hz==60){
                if(mode=='P'||expose||camera||adjustment||!(ph>0 && ph<1))return 11;
                kfg_interpolate_generate(&p,WIDTH,HEIGHT,a,b,ph,KFG_TRANSFER_SDR);
                if(p.n!=1 || kfg_warp_variant(&p.pass[0].params)!=7u)return 12;
            }else if(reassess()){
                kfg_current_pair(&p,WIDTH,HEIGHT,a,b,(b+1)%KFG_RING,KFG_TRANSFER_SDR);
                p.pass[p.n-1].params.t=ph;
            }
            else if(mode=='B')kfg_bridge_output(&p,WIDTH,HEIGHT,a,b,ph,ratio,KFG_TRANSFER_SDR);
            else if(mode=='S')kfg_settle_output(&p,WIDTH,HEIGHT,a,b,ph,KFG_TRANSFER_SDR);
            if(mode=='P'){
                kfg_predict_output(&p,WIDTH,HEIGHT,a,b,ph,KFG_TRANSFER_SDR);
                p.pass[0].params.lambda=ratio;
            }
            if(pause_canopy())p.pass[p.n-1].params.flags|=KFG_FLAG_CANOPY_PAUSE;
            if(slow)p.pass[p.n-1].params.flags|=KFG_FLAG_LONG_PAIR;
            p.pass[p.n-1].params.cut_threshold=adjustment;
            int span=arrival?tick-last:prev;
            p.pass[p.n-1].params.flags|=kfg_late_camera(camera,span);
            if(expose && span>=2)p.pass[p.n-1].params.radius=shutter_ticks(span);
            warp+=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            emit();
        }
        if(expose && ((mode=='N' && !arrival) || mode=='C')){
            unsigned real=mode=='C'?a:b;
            kfg_expose_output(&p,WIDTH,HEIGHT,(real+KFG_RING-1)%KFG_RING,real,shutter_ticks(prev),KFG_TRANSFER_SDR);
            p.pass[0].params.flags|=kfg_late_camera(camera,prev);
            warp+=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            fprintf(stderr,"E %d\n",tick);
            emit();
        }
        if(arrival){
            if(flow.n)an=ms(&e,&flow);
            valid=analyze;
            if(analyze&&kfg_vk_download_rgba16f(&v,&e.stats[b],st))return 7;
            if(hz!=60 && analyze && getenv("KFG_REPLAY_ORACLE")){
                double trust=0,gain=0;
                for(int j=6;j<KFG_STATS_WIDTH;++j){
                    trust+=st[4*j];gain+=st[4*j+1];
                }
                fprintf(stderr,"ORACLE %d %.6f %.6f\n",tick,trust/256.,gain/256.);
            }
            if(getenv("KFG_REPLAY_AXES"))fprintf(stderr,"SCALE %d %.4f %.4f\n",tick,st[12],st[14]);
            prev=tick-last;last=tick;
        }
        if(fractional())fprintf(stderr,"FRACTION %d\n",tick);
        fprintf(stderr,"T %d %u %c %d %.5f %.3f %.3f %.2f %.2f %.2f %.2f %.3f %.3f\n",tick,count-1,mode,delay,ph,an,warp,st[6],st[7],st[20],st[21],st[2],st[3]);
    }
    if(axes)fclose(axes);
    engine_destroy(&e);kfg_vk_destroy(&v);return 0;
}
