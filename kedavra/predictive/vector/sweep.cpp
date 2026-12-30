// SPDX-License-Identifier: GPL-3.0-or-later
// Independent pinhole camera. Perspective texture planes, two explicit foliage
// depths and a bright coastal village. Only the evaluation code may read labels.
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <vector>
#include <random>
#include <initializer_list>
extern "C" {
struct cairo_t; struct cairo_surface_t;
cairo_surface_t *cairo_image_surface_create(int,int,int);
unsigned char *cairo_image_surface_get_data(cairo_surface_t *);
cairo_t *cairo_create(cairo_surface_t *);
void cairo_surface_flush(cairo_surface_t *);
void cairo_surface_destroy(cairo_surface_t *);
void cairo_destroy(cairo_t *);
void cairo_scale(cairo_t*,double,double);
void cairo_set_source_rgb(cairo_t*,double,double,double);
void cairo_move_to(cairo_t*,double,double);
void cairo_line_to(cairo_t*,double,double);
void cairo_set_line_width(cairo_t*,double);
void cairo_stroke(cairo_t*);
void cairo_rectangle(cairo_t*,double,double,double,double);
void cairo_fill(cairo_t*);
void cairo_arc(cairo_t*,double,double,double,double,double);
int cairo_surface_status(cairo_surface_t*);
}
using namespace std;
constexpr int W=1280,H=800,U=3000,V=1500,S=2; constexpr float F=800.f;
static mt19937 gen(71102);
static float uniform(float a,float b){return a+(b-a)*float(gen()>>8)/16777216.f;}
static cairo_t *cr;
static void color(int rgb){cairo_set_source_rgb(cr,((rgb>>16)&255)/255.,((rgb>>8)&255)/255.,(rgb&255)/255.);}
static void rect(float x,float y,float w,float h,int rgb){color(rgb);cairo_rectangle(cr,x,y,w,h);cairo_fill(cr);}
static void disc(float x,float y,float r,int rgb){color(rgb);cairo_arc(cr,x,y,r,0,6.283185307);cairo_fill(cr);}
static void line(float x,float y,float a,float b,float w,int rgb){
    color(rgb);cairo_set_line_width(cr,w);cairo_move_to(cr,x,y);cairo_line_to(cr,a,b);cairo_stroke(cr);
}
static void poly(initializer_list<float> p,int rgb){
    auto i=p.begin(); color(rgb);cairo_move_to(cr,*i,*(i+1));
    for(i+=2;i!=p.end();i+=2)cairo_line_to(cr,*i,*(i+1));
    cairo_fill(cr);
}
static int mix24(int a,int b,float f){
    int u=0;
    for(int s=0;s<24;s+=8)u|=int(((a>>s)&255)*(1-f)+((b>>s)&255)*f+.5f)<<s;
    return u;
}
static void backdrop(){
    for(int j=0;j<V;j++)rect(0,j,U,1,j<800?mix24(0x7abde6,0xffedc3,j/800.f):mix24(0xbde7ea,0x3780ae,(j-800)/700.f));
    disc(1665,551,80,0xfff9d5);
    for(int j=0;j<20;j++){
        float x=uniform(140,U-140),y=uniform(300,600);
        for(int i=0;i<32;i++)disc(x+uniform(-112,112),y+uniform(-9,9),uniform(6,23),0xf5f2ee);
    }
    for(int j=0;j<3;j++){
        float old=700;
        for(int i=0;i<U;i+=10){
            float h=670+41*j+sin(i*.027+j)*12+cos(.008*i+j)*47+uniform(-8,8);
            poly({float(i),old,float(i+10),h,i+10.f,808.f,float(i),808.f},j==0?0xb5c9dc:j==1?0x9cb4c8:0x7794ac);
            old=h;
        }
    }
    for(int i=0;i<2900;i++){
        float x=uniform(0,U),y=uniform(810,1480);
        line(x,y,x+uniform(1,63),y,uniform(.65f,2),i%3?0x95c6d9:0xe6eacb);
    }
    for(float x=80;x<U-70;x+=84){
        float y=uniform(730,793),w=uniform(49,83);
        int face=gen()%2?0xf9dfb9:0xf9f3dc;
        rect(x,y,w,812-y,face);
        poly({x-5,y,x+w*.42f,y-22,x+w+5,y},0xbb6f57);
        for(float col=x+6;col<x+w-9;col+=13)
            for(float row=y+6;row<800;row+=18){
                rect(col,row,7,10,0x4c6886);rect(col+3,row,1,10,0xdbc2ae);
            }
    }
    rect(0,808,U,7,0x536d86);
    for(float x=0;x<U;x+=229){
        float y=uniform(865,1060),h=uniform(32,85);
        poly({x-31,y,x+29,y,x+22,y+9,x-26,y+9},0x496689);
        line(x,y,x,y-h,2,0x697c99);
        poly({x+2,y-h+2,x+2,y-5,x+27,y-5},0xfff3dc);
        poly({x-2,y-h+12,x-2,y-5,x-19,y-5},0xe4b796);
    }
}
static const int shades[]={0x13472b,0x276339,0x328047,0x489a3c,0x75b444,0x96ca55};
static void leaves(float x,float y,float r,int amount){
    for(int i=0;i<amount;i++){
        float t=uniform(0,6.2831853f),d=r*sqrtf(uniform(0,1));
        float a=x+d*cosf(t),b=y+.78f*d*sinf(t),l=uniform(2,8);
        float rot=t+uniform(-1,1),u=l*cosf(rot),v=l*sinf(rot);
        int g=clamp(int(2.4-2*(b-y)/r+uniform(-2,2)),0,5);
        poly({a-u,b-v,a-.44f*v,b+.44f*u,a+u,b+v,a+.44f*v,b-.44f*u},shades[g]);
    }
}
static void limb(float x,float y,float angle,float len,float thick,int level){
    float a=x+len*sinf(angle),b=y-len*cosf(angle);
    float d=uniform(-.07f,.07f)*len, mx=.5f*(x+a)+d,my=.5f*(y+b);
    int bark=level>=4?0x462829:0x653c32;
    line(x,y,mx,my,thick,bark);disc(mx,my,thick*.50f,bark);
    line(mx,my,a,b,.89f*thick,bark);disc(a,b,thick*.43f,bark);
    if(thick>3){
        line(x-thick*.28f,y,mx-thick*.28f,my,thick*.19f,0x96583b);
        line(mx-thick*.28f,my,a-thick*.23f,b,thick*.17f,0x825038);
        line(x+thick*.18f,y,mx+thick*.16f,my,thick*.07f,0x71412c);
    }
    if(level>0){
        float child=len*uniform(.68f,.84f);
        int m=gen()%2?1:-1;
        limb(a,b,angle+uniform(-.27f,.27f),child,.72f*thick,level-1);
        limb(a,b,angle+m*uniform(.34f,.93f),child*.87f,max(.82f,.56f*thick),level-1);
        if(level>2 && gen()%3==0)limb(mx,my,angle-m*uniform(.43f,1.1f),child*.72f,.41f*thick,level-2);
    }else if(gen()%5!=0)leaves(a,b,uniform(10,27),int(uniform(14,48)));
}
static void tree(float x,float y,float scale){
    for(int i=-1;i<=1;i++)limb(x+i*7,y,.31f*i+uniform(-.1f,.1f),scale*uniform(131,194),scale*uniform(11,26),6);
}
static void bush(float x,float y,float scale){
    for(int j=-7;j<=7;++j)limb(x+3*j,y,.15f*j,scale*uniform(34,58),scale*3.4f,3);
}
using V4=float __attribute__((vector_size(16)));
using B4=unsigned char __attribute__((vector_size(4)));
struct Plane {
    cairo_surface_t *canvas;B4 *data;
    Plane(){
        canvas=cairo_image_surface_create(0,U*S,V*S);
        if(cairo_surface_status(canvas))abort();
        cr=cairo_create(canvas);cairo_scale(cr,S,S);
    }
    void done(){
        cairo_destroy(cr);cairo_surface_flush(canvas);
        data=reinterpret_cast<B4*>(cairo_image_surface_get_data(canvas));
    }
    ~Plane(){cairo_surface_destroy(canvas);}
    V4 get(float x,float y)const{
        int i=int(x),j=int(y);
        float a=x-i,b=y-j;
        const B4* p=data+i+j*(U*S);
        V4 r=__builtin_convertvector(p[0],V4)*(1-a)+__builtin_convertvector(p[1],V4)*a;
        p+=U*S;
        return r*(1-b)+(__builtin_convertvector(p[0],V4)*(1-a)+__builtin_convertvector(p[1],V4)*a)*b;
    }
};
static B4 rgba[H][W];
static unsigned char mask[H][W];
int main(int argc,char **argv){
    if(argc!=6 && argc!=7)return 1;
    FILE *poses=argc==7?fopen(argv[6],"r"):nullptr;
    if(argc==7 && !poses)return 1;
    int n=atoi(argv[2]),hz=atoi(argv[3]);
    if(n<1||n>360||(hz!=90&&hz!=80&&hz!=60))return 1;
    FILE *rgb=fopen(argv[4],"wb"),*tag=fopen(argv[5],"wb"); if(!rgb||!tag)return 2;
    Plane far;backdrop(); far.done();
    Plane mid;
    for(int i=-4;i<=4;i++)tree(1500+i*260,1008+uniform(-18,20),uniform(.73f,1.f));
    for(int i=-8;i<=8;i++)bush(1500+i*135,1030,uniform(.7f,1.25f));
    mid.done();
    Plane near;
    tree(1050,1244,1.36f);tree(1745,1230,1.43f);tree(2160,1220,1.3f);
    for(int i=-5;i<=5;i++)bush(1500+i*211,1214,uniform(1.48f,2.4f));
    near.done();
    for(int t=0;t<n;t++){
        // A non-planar panorama. Recover every reference ray independently.
        float v=atof(argv[1]),a=t<27?t:t<32?26: t<60?26-.85f*(t-31):2.2f;
        float z=0;
        if(v<0){ // moving forward while steering, then reverse both
            v=-v;
            a=t<27?t:t<32?26: t<60?26-.85f*(t-31):2.2f;
            z=.036f*(a-12);
        }
        float angle=(a-13)*v*float(M_PI/180)/hz;
        if(poses && fscanf(poses,"%f %f",&angle,&z)!=2)return 4;
        float mx=U*S*.5f-.5f,my=V*S*.5f-.5f;
        float u[W*2],vscale[W*2];
        for(int i=0;i<2*W;i++){
            float x=(.5f*i+.25f-W*.5f)/F;
            float theta=atanf(x)+angle;
            u[i]=S*F*theta;
            vscale[i]=S/sqrtf(1+x*x);
        }
        #pragma omp parallel for schedule(static)
        for(int y=0;y<H;y++)for(int x=0;x<W;x++){
            V4 rgbSum={0,0,0,0};
            float nearSum=0,midSum=0;
            for(int j=0;j<4;j++){
                float dy=y+.25f+.5f*(j>>1)-H*.5f;
                auto read=[&](const Plane& p,float d){
                    int ix=x*2+(j&1);
                    float r=1-z/d,tx=mx+u[ix]*r;
                    if(tx<0)tx+=U*S;
                    if(tx>U*S-2)tx-=U*S;
                    return p.get(std::clamp(tx,0.f,float(U*S-2)),my+dy*vscale[ix]*r);};
                V4 fg=read(near,4),mg=read(mid,8),bg=read(far,15);
                float r=1-fg[3]/255;
                rgbSum+=fg+r*(mg+(1-mg[3]/255)*bg);
                nearSum+=fg[3];midSum+=mg[3]*r;
            }
            int r=int(rgbSum[2]*.25f+.5f),g=int(rgbSum[1]*.25f+.5f),b=int(rgbSum[0]*.25f+.5f);
            rgba[y][x]=B4{(unsigned char)r,(unsigned char)g,(unsigned char)b,255};
            int id=nearSum>950?3:midSum>950?1:0;
            if(nearSum+midSum<25)mask[y][x]=0;
            else if(id&&g-max(r,b)>22)mask[y][x]=id+1;
            else if(id&&r-g>10&&77*r+150*g+29*b<115*256)mask[y][x]=id;
            else mask[y][x]=255;
        }
        if(fwrite(rgba,1,sizeof rgba,rgb)!=sizeof rgba || fwrite(mask,1,sizeof mask,tag)!=sizeof mask)return 3;
    }
    int e=fclose(rgb);return e||fclose(tag);
}
