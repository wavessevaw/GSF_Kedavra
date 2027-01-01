// SPDX-License-Identifier: GPL-3.0-or-later
// Run production SPIR-V, including both fallback and visually mismatched
// packets. STATS and WARP see only real endpoints 0,3,6. Frames 4 and 5
// are held out until after readback. The standalone host is synchronous.
#define KFG_TRACE
#include "../../predictive/replay.c"
#include <assert.h>
static int mv;static unsigned char vecs[3*192*120];
enum { DX=192,DY=120,N=DX*DY*4 };
static uint8_t cells[3*N],feed[3*N+sizeof vecs],ref[BYTES],test[BYTES],plain[BYTES];
static kfg_vk_image atlas;
static const kfg_vk_image *lookup(void *e,kfg_image_ref r){
    return r.role==KFG_ROLE_NONE && r.level==77? &atlas:resolve(e,r);
}
static void run(engine *e,kfg_plan *p,int direct){
    kfg_vk *v=e->vk;
    for(unsigned i=0;i<p->n;i++){
        kfg_pass *x=p->pass+i;
        if(!direct)continue;
        if(x->shader==KFG_SHADER_STATS && x->nslots==6 && (x->params.flags&KFG_FLAG_ORACLE))
            x->params.radius=3;
        else if(x->shader!=KFG_SHADER_WARP)continue;
        x->params.flags|=(KFG_FLAG_DIRECT)|(mv?KFG_FLAG_NATIVE_FLOW:0);
        x->slots[6]=kfg_ref(KFG_ROLE_NONE,0,77);x->nslots=7;
    }
    kfg_vk_begin(v);assert(!kfg_vk_record(v,p,lookup,e));assert(!kfg_vk_submit_wait(v));
}
static void get(FILE *f,int i,void *rgb,void *z){
    assert(!fseek(f,(long)i*(BYTES+N+(mv?N/4:0)),SEEK_SET));
    assert(fread(rgb,1,BYTES,f)==BYTES);
    if(z)assert(fread(z,1,N,f)==N);
    if(z && mv)assert(fread(vecs+(2-i/3)*(N/4),1,N/4,f)==N/4);
}
int main(int argc,char **argv){
    assert(argc==4 || argc==5);mv=argc==5?atoi(argv[4]):0;
    FILE *f=fopen(argv[2],"rb"),*pics=fopen(argv[3],"wb");assert(f&&pics);
    kfg_vk v;engine e;
    assert(!kfg_vk_init(&v,argv[1],0));
    assert(!engine_init(&e,&v,WIDTH,HEIGHT,VK_FORMAT_R8G8B8A8_UNORM));
    assert(!kfg_vk_image_create(&v,&atlas,VK_FORMAT_R8G8B8A8_UNORM,DX,DY*3+(mv?DY*3/4:0)));
    for(unsigned i=0;i<3;i++){
        get(f,3*i,pixels,cells+(2-i)*N);
        assert(!kfg_vk_upload_rgba8(&v,&e.color[i],pixels));
        kfg_vk_image_destroy(&v,&e.stats[i]);
        assert(!kfg_vk_image_create(&v,&e.stats[i],VK_FORMAT_R16G16B16A16_SFLOAT,KFG_STATS_WIDTH+1,1));
    }
    kfg_tuning t=kfg_default_tuning();kfg_plan p;
    for(int b=0;b<=1;b++){
        kfg_interpolate_analyze(&p,WIDTH,HEIGHT,0,b,(b+1)%3,b,-1,&t);run(&e,&p,0);
    }
    t.camera_ratio=1.f;
    float st[(KFG_STATS_WIDTH+1)*4]={0};
    for(int phase=1;phase<=2;phase++){
        for(int variant=0;variant<5;variant++){
            memcpy(feed,cells,sizeof cells);
            if(mv)memcpy(feed+sizeof cells,vecs,sizeof vecs);
            if(variant==1)memset(feed,127,sizeof feed); // unrelated
            if(variant==2){memcpy(feed,cells+N,N);memcpy(feed+N,cells,N);} // reversed
            if(variant==3)memcpy(feed+2*N,cells+N,N); // duplicated
            assert(!kfg_vk_upload_rgba8(&v,&atlas,feed));
            kfg_interpolate_analyze(&p,WIDTH,HEIGHT,1,2,0,1,1,&t);
            run(&e,&p,variant);
            assert(!kfg_vk_download_rgba16f(&v,&e.stats[2],st));
            float *tag=st+4*KFG_STATS_WIDTH;
            if(variant){
                fprintf(stderr,"phase=%d variant=%d tag=%.0f/%.0f cut=%.0f yaw=%.1f\n",phase,variant,tag[0],tag[1],st[0],st[20]);
                if(variant==4){
                    assert(tag[0]==2 && tag[1]==1);
                    fprintf(stderr,"motion scale %.0f %.0f\n",tag[2],tag[3]);
                    if(mv==4)assert(tag[2]==WIDTH && tag[3]==0);
                    else assert(!tag[2] && !tag[3]);
                }
                else assert(!tag[0] && !tag[1]);
            }
            kfg_pair_draw(&p,WIDTH,HEIGHT,1,2,phase/3.f,KFG_TRANSFER_SDR,0,3,0);
            run(&e,&p,variant);
            assert(!kfg_vk_download_rgba8(&v,&e.output,test));
            if(!variant)memcpy(plain,test,BYTES);
            if(variant>0 && variant<4)assert(!memcmp(plain,test,BYTES));
        }
        get(f,3+phase,ref,NULL);
        unsigned changed=0,better=0,worse=0;double before=0,after=0;
        for(int i=0;i<BYTES;i+=4){
            int a=0,b=0;for(int j=0;j<3;j++){a+=abs(ref[i+j]-plain[i+j]);b+=abs(ref[i+j]-test[i+j]);}
            before+=a;after+=b;better+=a>b;worse+=a<b;changed+=memcmp(plain+i,test+i,3)!=0;
        }
        printf("%d,%u,%u,%u,%.6f,%.6f\n",phase,changed,better,worse,before/(WIDTH*HEIGHT*3.),after/(WIDTH*HEIGHT*3.));
        fwrite(ref,1,BYTES,pics);fwrite(plain,1,BYTES,pics);fwrite(test,1,BYTES,pics);
    }
    fclose(f);fclose(pics);
    kfg_vk_image_destroy(&v,&atlas);
    engine_destroy(&e);kfg_vk_destroy(&v);
}
