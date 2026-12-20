// SPDX-License-Identifier: GPL-3.0-or-later
#define main original_benchmark
#include "kfg_vktest.c"
#undef main
#include "kfg_predict.h"
#define WIDTH 1280
#define HEIGHT 800
#define BYTES (WIDTH*HEIGHT*4)
static unsigned char pixels[BYTES];
static double ms(engine *e, kfg_plan *p) {
    double ns[KFG_MAX_PASSES], total=0; uint32_t n=0;
    if(run_plan(e,p,ns,&n)||n!=p->n)abort();
    for(unsigned i=0;i<n;++i)total+=ns[i];
    return total*1e-6;
}
static void emit(void){ if(fwrite(pixels,1,BYTES,stdout)!=BYTES)abort(); }
static int samples(const char *name) {
    scene s=SCENES[0]; bool found=false;
    for(unsigned i=0;i<sizeof(SCENES)/sizeof(*SCENES);i++)
        if(!strcmp(name,SCENES[i].name)){s=SCENES[i];found=true;}
    for(unsigned i=0;i<sizeof(HARD)/sizeof(*HARD);i++)
        if(!strcmp(name,HARD[i].name)){s=HARD[i];found=true;}
    bool reverse=!strcmp(name,"reverse"), particles=!strcmp(name,"particles");
    if(!found && !reverse && !particles)return 2;
    for(int f=0;f<=12;++f) {
        double t=f/3.;
        if(reverse && t>2)t=4-t;
        if(s.kind==S_CUT)t-=1.5;
        render(&s,t,WIDTH,HEIGHT,pixels);
        if(particles)for(int j=0;j<320;j++){
            if(f<(j%10))continue;
            int x=(j*571+f*(j%40-17)+1280)%1280,y=(j*239+f*7)%800;
            for(int i=-6;i<=6;i++)for(int k=-6;k<=6;k++){
                if(x+i<0||x+i>=1280||y+k<0||y+k>=800)continue;
                double opacity=0.65*(1.-(i*i+k*k)/42.);
                if(opacity<=0)continue;
                unsigned char *p=pixels+4*((y+k)*WIDTH+x+i);
                for(int c=0;c<3;c++)p[c]=(unsigned char)((1-opacity)*p[c]+opacity*(255-90*c));
            }
        }
        emit();
    }
    return 0;
}
#ifndef KFG_TRACE
int main(int argc,char **argv){
    if(argc==3 && !strcmp(argv[1],"render"))return samples(argv[2]);
    if(argc!=4)return 2;
    int bridge=!strcmp(argv[2],"bridge"),stable=!strcmp(argv[2],"stable"), m=atoi(argv[3]);
    if((!stable && !bridge && strcmp(argv[2],"predict")) || (m!=2&&m!=3))return 2;
    kfg_vk v; engine e;
    if(kfg_vk_init(&v,argv[1],0)||!v.timestamps||engine_init(&e,&v,WIDTH,HEIGHT,VK_FORMAT_R8G8B8A8_UNORM))return 3;
    fprintf(stderr,"DEVICE %s %s\n",v.device_name,v.driver_info);
    double prior=0;
    for(unsigned f=0;;++f){
        size_t got=fread(pixels,1,BYTES,stdin);
        if(!got && feof(stdin))break;
        if(got!=BYTES)return 4;
        unsigned b=f%KFG_RING,a=(f+KFG_RING-1)%KFG_RING;
        if(kfg_vk_upload_rgba8(&v,&e.color[b],pixels))return 5;
        kfg_tuning tune=kfg_default_tuning();
        if(f>1)tune.camera_ratio=1.0f;
        kfg_plan p;
        if(bridge && f>=2){
            kfg_bridge_output(&p,WIDTH,HEIGHT,a,b,1.f/m,1.f,KFG_TRANSFER_SDR);
            double cost=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            fprintf(stderr,"COST %u %d %.6f %.6f\n",f-1,1,prior,cost);
            emit();fflush(stdout);
        }
        if(stable)kfg_plan_analyze(&p,WIDTH,HEIGHT,a,b,b,f>0,f>1?(int)a:-1,&tune);
        else kfg_predict_analyze(&p,WIDTH,HEIGHT,a,b,f>0,f>1?(int)a:-1,&tune);
        double an=ms(&e,&p);
        if(bridge && f>=2 && m==3) {
            kfg_settle_output(&p,WIDTH,HEIGHT,a,b,2.f/3,KFG_TRANSFER_SDR);
            double cost=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            fprintf(stderr,"COST %u 2 %.6f %.6f\n",f-1,prior,cost);
            emit();fflush(stdout);
        }
        prior=an;
        if(bridge)continue;
        if(!f)continue;
        for(int j=1;j<m-bridge;++j){
            if(stable)kfg_plan_generate(&p,WIDTH,HEIGHT,a,b,b,(float)j/m,0);
            else kfg_predict_output(&p,WIDTH,HEIGHT,a,b,(float)j/m,KFG_TRANSFER_SDR);
            double cost=ms(&e,&p);
            if(kfg_vk_download_rgba8(&v,&e.output,pixels))return 6;
            fprintf(stderr,"COST %u %d %.6f %.6f\n",f,j,an,cost);
            emit(); fflush(stdout);
        }
    }
    engine_destroy(&e);kfg_vk_destroy(&v);return 0;
}
#endif
