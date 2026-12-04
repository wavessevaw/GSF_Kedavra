#include <math.h>
#include <stdint.h>
static int cl(int a,int n){return a<0?0:a>=n?n-1:a;}
static float sat(float x){return fminf(1.f,fmaxf(0.f,x));}
int sep(const float *src,float *dst,uint8_t *coverage,int w,int h,int taps,const float *W,const int *IDX){
 if(!src||!dst||!coverage||w<=0||h<=0||w%4||h%4||(taps!=4&&taps!=6))return -1;
 int ow=w/4*5;float ctx[180][4],inter[180];
 for(int gy=0;gy<h;gy+=16)for(int gx=0;gx<w;gx+=8){
 for(int y=0;y<18;y++)for(int x=0;x<10;x++){int s=(cl(gy+y-1,h)*w+cl(gx+x-1,w))*3,q=y*10+x;for(int c=0;c<3;c++)ctx[q][c]=src[s+c];ctx[q][3]=ctx[q][0]*.2126f+ctx[q][1]*.7152f+ctx[q][2]*.0722f;}
 for(int y=0;y<18;y++)for(int x=0;x<10;x++){float v=0;int q=(x%5)*taps,start=y*10+(x/5)*4;for(int k=0;k<taps;k++)v+=W[q+k]*ctx[start+IDX[q+k]][3];inter[y*10+x]=v;}
 for(int ty=0;ty<4;ty++)for(int tx=0;tx<2;tx++){
 int ox=gx+tx*4,oy=gy+ty*4;if(ox>=w||oy>=h)continue;int start=ty*40+tx*4;
 for(int y=0;y<5;y++)for(int x=0;x<5;x++){
 float v=0;for(int k=0;k<taps;k++)v+=W[y*taps+k]*inter[(ty*4+IDX[y*taps+k])*10+tx*5+x];
 float fx=(x+.5f)*.8f+.5f,fy=(y+.5f)*.8f+.5f;int ix=(int)fx,iy=(int)fy,q=start+iy*10+ix;fx-=ix;fy-=iy;float b[4];for(int c=0;c<4;c++){float a=ctx[q][c]*(1-fx)+ctx[q+1][c]*fx,d=ctx[q+10][c]*(1-fx)+ctx[q+11][c]*fx;b[c]=a*(1-fy)+d*fy;}float residual=v-b[3];int p=(oy/4*5+y)*ow+ox/4*5+x;coverage[p]++;for(int c=0;c<3;c++)dst[p*3+c]=sat(b[c]+residual);
 }
 }
 }
 return 0;
}
