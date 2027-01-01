// SPDX-License-Identifier: GPL-3.0-or-later
// Offline Vulkan replay. Synchronous readback is for laboratory scoring only.
#define KFG_TRACE
#include "replay.c"
extern char plan_pair(int,unsigned,unsigned,int,int,const float *,const float *,
                      unsigned *,unsigned *,float *,float *,unsigned *,int *,int *);
int main(int argc,char **argv){
    if(argc<6 || atoi(argv[3])!=0)return 2;
    kfg_vk v;engine e;
    if(kfg_vk_init(&v,argv[1],0)||!v.timestamps||engine_init(&e,&v,WIDTH,HEIGHT,VK_FORMAT_R8G8B8A8_UNORM))return 3;
    const char *path=getenv("KFG_REPLAY_PAD");
    FILE *axes=path?fopen(path,"r"):NULL;
    if(path&&!axes)return 8;
    unsigned hz=getenv("KFG_REPLAY_HZ")?atoi(getenv("KFG_REPLAY_HZ")):90;
    if(hz<30||hz>240)return 2;
    const uint64_t dt=1000000000ull/hz;
    unsigned count=0;
    int end=atoi(argv[argc-1]),prev=0,last=0,valid=0;
    float st[KFG_STATS_WIDTH*4]={0};
    for(int tick=0;tick<=end;++tick){
        int arrival=count+3<(unsigned)argc&&tick==atoi(argv[3+count]);
        if(arrival)++count;
        if(!count)return 4;
        unsigned b=(count-1)%3,a=(b+2)%3,left=0,right=0,delay=0;
        float ph=0,adj=0,pad[6];
        int analyze=0,immediate=0;
        if(axes)for(int j=0;j<6;++j)if(fscanf(axes,"%f",pad+j)!=1)return 9;
        char mode=plan_pair(tick,hz,count,arrival,valid,st,axes?pad:NULL,
                            &left,&right,&ph,&adj,&delay,&analyze,&immediate);
        kfg_plan flow,p;
        double warp=0,an=0;
        if(arrival){
            if(fread(pixels,1,BYTES,stdin)!=BYTES||kfg_vk_upload_rgba8(&v,&e.color[b],pixels))return 5;
            kfg_tuning tune=kfg_default_tuning();
            int seed=analyze&&valid&&!st[0]?(int)a:-1;
            tune.camera_ratio=seed>=0?kfg_camera_ratio(dt*prev,dt*(tick-last)):0.f;
            kfg_interpolate_analyze(&flow,WIDTH,HEIGHT,analyze?a:b,b,(b+1)%3,analyze,seed,&tune);
            if(immediate){warp=ms(&e,&flow);flow.n=0;}
        }
        if(mode=='B'||mode=='S'){
            unsigned span=immediate?tick-last:prev;
            if(span<2 || span>5 || !(ph>0&&ph<1))return 11;
            kfg_pair_draw(&p,WIDTH,HEIGHT,left,right,ph,KFG_TRANSFER_SDR,adj,
                          hz==60?(span*3+1)/2:span,0);
            if(p.n!=1||kfg_warp_variant(&p.pass[0].params)!=7u)return 12;
            warp+=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            emit();
        }else if(mode!='R'&&mode!='N'&&mode!='C')return 10;
        if(arrival){
            if(flow.n)an=ms(&e,&flow);
            valid=analyze;
            if(analyze&&kfg_vk_download_rgba16f(&v,&e.stats[b],st))return 7;
            prev=tick-last;last=tick;
        }
        fprintf(stderr,"T %d %u %c %u %.5f %.3f %.3f %.2f %.2f %.2f %.2f %.3f %.3f\n",
            tick,count-1,mode,delay,ph,an,warp,st[6],st[7],st[20],st[21],st[2],st[3]);
    }
    if(axes)fclose(axes);
    engine_destroy(&e);kfg_vk_destroy(&v);return 0;
}
