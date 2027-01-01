// SPDX-License-Identifier: GPL-3.0-or-later
// One atlas belongs to one pair for its entire life in the Gamescope ring.
// Index 0 is newest. No interpolation between depth levels or packet rows.
#define KFG_FLAG_DIRECT (1 << 27)
const ivec2 directSize=ivec2(192,120);
const ivec2 directTag=ivec2(262,0);
vec4 directCell(ivec2 cell,int index){
    return texelFetch(s_samplers[6],cell+ivec2(0,index*directSize.y),0);
}
#define KFG_FLAG_NATIVE_FLOW (1 << 28)
// RG16F is only a candidate, never sufficient proof of velocity. The
// overlay carries its original half bits in an RGBA8 plane.
vec2 directVector(ivec2 cell,int index){
    int i=(cell.y/2)*(directSize.x/2)+cell.x/2;
    ivec2 at=ivec2(i%directSize.x,(3*directSize.y)+index*(directSize.y/4)+i/directSize.x);
    uvec4 b=uvec4(texelFetch(s_samplers[6],at,0)*255.+.5);
    vec2 v=unpackHalf2x16(b.x|(b.y<<8)|(b.z<<16)|(b.w<<24));
    return all(lessThanEqual(abs(v),vec2(1024.)))?v:vec2(0.);
}
#ifdef DIRECT_VALIDATE
shared ivec2 matched;
vec3 votes(float value,float optical,float extent){
    vec3 cand=value*vec3(1.,extent,.5*extent);
    vec3 residual=abs(abs(cand)-abs(optical));
    return abs(optical)>4.?sign(optical)*sign(cand)*vec3(lessThan(residual,vec3(1.+abs(optical)*.13))):vec3(0.);
}
float convention(vec3 sums,float span,float moving){
    vec3 v=abs(sums);
    int i=v.x>v.y?0:1;
    if(v.z>v[i])i=2;
    if(v[i]<max(32.,.40*moving) || max(v[(i+1)%3],v[(i+2)%3])>.35*v[i])return 0.;
    return sign(sums[i])*vec3(1.,span,span*.5)[i];
}
int directWinner(vec3 error){
    int i=error.x<error.y?0:1;
    if(error.z<error[i])i=2;
    float next=min(error[(i+1)%3],error[(i+2)%3]);
    return error[i]<.014 && error[i]+.006<next ? i:-1;
}
// Final STATS workgroup. All 256 lanes participate. Reuse earlier reductions'
// shared arrays only after every consumer has finished reading them.
void directMatch(uint lid,float cut){
    barrier();
    ivec2 cell=ivec2(int(lid)&15,int(lid)>>4);
    ivec2 q=(cell*2+1)*directSize/32;
    ivec2 px=(q*2+1)*textureSize(s_samplers[4],0)/(directSize*2);
    float a=kfg_luma(texelFetch(s_samplers[4],px,0).rgb);
    float b=kfg_luma(texelFetch(s_samplers[5],px,0).rgb);
    vec3 witness=vec3(directCell(q,0).b,directCell(q,1).b,directCell(q,2).b);
    s_acc[lid]=min(abs(witness-a),vec3(.20));
    vec3 e=min(abs(witness-b),vec3(.20));
    s_bad[lid]=e.x;s_mc[lid]=e.y;s_zero[lid]=e.z;s_inc[lid]=min(abs(a-b),.20);
    barrier();
    for(uint stepSize=128u;stepSize>0u;stepSize>>=1u){
        if(lid<stepSize){
            uint j=lid+stepSize;
            s_acc[lid]+=s_acc[j];
            s_bad[lid]+=s_bad[j];s_mc[lid]+=s_mc[j];s_zero[lid]+=s_zero[j];s_inc[lid]+=s_inc[j];
        }
        barrier();
    }
    if(lid==0u){
        vec3 left=s_acc[0]/256.,right=vec3(s_bad[0],s_mc[0],s_zero[0])/256.;
        if(u_radius<3){left.z=1.;right.z=1.;}
        int i=directWinner(left),j=directWinner(right);
        bool ok=cut<.5 && s_inc[0]>.009*256. && i>j && j>=0 && u_radius>=2;
        matched=ok?ivec2(i,j):ivec2(-1);
    }
    barrier();
    vec2 dims=vec2(textureSize(s_samplers[5],0));
    vec2 scale=vec2(0.);
    if((u_flags&KFG_FLAG_NATIVE_FLOW)!=0 && matched.y>=0){
        ivec2 tile=min((cell*2+1)*u_srcSize/32,u_srcSize-1);
        vec2 opt=texelFetch(s_samplers[2],tile,0).zw*dims/vec2(u_fullSize);
        vec2 mv=directVector(q,matched.y);
        vec3 vy=votes(mv.y,opt.y,dims.y);
        s_acc[lid]=votes(mv.x,opt.x,dims.x);
        s_bad[lid]=vy.x;s_mc[lid]=vy.y;s_zero[lid]=vy.z;
        s_supported[lid]=uint(abs(opt.x)>4.)+(uint(abs(opt.y)>4.)<<16);
        barrier();
        for(uint k=128u;k>0u;k>>=1u){
            if(lid<k){
                uint j=lid+k;s_acc[lid]+=s_acc[j];
                s_bad[lid]+=s_bad[j];s_mc[lid]+=s_mc[j];s_zero[lid]+=s_zero[j];
                s_supported[lid]+=s_supported[j];
            }
            barrier();
        }
        if(lid==0u){
            scale.x=convention(s_acc[0],dims.x,float(s_supported[0]&65535u));
            scale.y=convention(vec3(s_bad[0],s_mc[0],s_zero[0]),dims.y,float(s_supported[0]>>16));
        }
    }
    if(lid==0u){
        imageStore(dst,directTag,vec4(matched+1,scale));
    }
}
#else
// The same convention works with conventional Z and reversed Z. This is
// relative ordering inside a pair, not linear world-space distance.
float proximity(vec2 q,int i,float y){
    ivec2 cell=clamp(ivec2((q+.5)*vec2(directSize)/vec2(u_fullSize)),ivec2(0),directSize-1);
    vec4 m=directCell(cell,i);
    if(m.a<.99 || abs(m.b-y)>.095)return -1.;
    return dot(m.rg,vec2(256.,1.)/257.);
}
// Repeated foliage can agree at a single pixel even as the branch moves.
// Require a spatially supported layer at the SAME screen location across
// both real frames, in addition to the per-ray depth ordering.
bool fixedSurface(vec2 q,ivec2 pair,float front){
    ivec2 c=ivec2((q+.5)*vec2(directSize)/vec2(u_fullSize));
    if(any(lessThan(c,ivec2(2))) || any(greaterThanEqual(c,directSize-2)))return false;
    int consistent=0;
    for(int i=0;i<9;i++){
        int j=(i-1)&3;
        ivec2 off=i==0?ivec2(0):j==0?ivec2(-1,0):j==1?ivec2(1,0):j==2?ivec2(0,-1):ivec2(0,1);
        if(i>4)off*=2;
        vec4 a=directCell(c+off,pair.x),b=directCell(c+off,pair.y);
        float za=dot(a.rg,vec2(256.,1.)/257.),zb=dot(b.rg,vec2(256.,1.)/257.);
        bool ok=min(a.a,b.a)>.99 && abs(a.b-b.b)<.019 &&
                abs(za-zb)<.04*front && abs(za-front)<.10*front;
        if(i==0 && !ok)return false;
        consistent+=int(ok);
        if(i-consistent>=2)return false;
    }
    return consistent>=7;
}
// A nearer layer obscures the camera ray at one endpoint but is absent
// from the target in BOTH real frames. Keep the exposed surface. Never
// synthesize colour from depth. A mismatch falls through to normal flow.
bool directReveal(vec2 pixel,vec2 from,vec2 to,vec3 a,vec3 b,vec3 x,vec3 y,out vec3 result){
    ivec2 pair=ivec2(texelFetch(s_samplers[3],directTag,0).xy)-1;
    if(pair.y<0 || pair.x<=pair.y || pair.x>2)return false;
    float za=proximity(from,pair.x,kfg_luma(x)),zb=proximity(to,pair.y,kfg_luma(y));
    if(min(za,zb)<0. || abs(za-zb)<max(.0015,.27*max(za,zb)))return false;
    float pa=proximity(pixel,pair.x,kfg_luma(a)),pb=proximity(pixel,pair.y,kfg_luma(b));
    float farZ=min(za,zb);
    if(min(pa,pb)<0. || max(abs(pa-farZ),abs(pb-farZ))>max(.00075,.12*farZ))return false;
    if(!fixedSurface(za>zb?from:to,pair,max(za,zb)))return false;
    result=za<zb?x:y;
    return true;
}
// Follow B's verified motion back to A. If that ray is hidden by a
// stationary occluder in B, require corroboration from the earlier
// motion attachment and the actual depth ordering in both frames.
bool nativePair(vec2 p,vec4 tag,vec2 optical,out vec3 result){
    if(tag.y<1. || tag.y>2. || all(equal(tag.zw,vec2(0.))))return false;
    vec2 dims=vec2(directSize)/vec2(u_fullSize);
    int j=int(tag.y)-1;
    vec2 d=directVector(ivec2((p+.5)*dims),j)*tag.zw;
    if(dot(d,d)<16. || dot(d,d)>65536. || length(d-optical)<2.)return false;
    vec2 b=p-(1.-u_t)*d;
    if(!inside(b))return false;
    vec2 next=directVector(ivec2((b+.5)*dims),j)*tag.zw;
    bool lost=length(next-d)>max(3.,.14*length(d));
    if(lost){
        vec2 a=p+u_t*d;
        if(!inside(a))return false;
        vec2 prior=directVector(ivec2((a+.5)*dims),int(tag.x)-1)*tag.zw;
        if(length(prior-d)>max(3.,.14*length(d)))return false;
        next=d;
    }
    vec2 a=p+u_t*next;b=p-(1.-u_t)*next;
    if(!inside(a)||!inside(b)||covered(a)||covered(b))return false;
    vec3 x=kfg_tap(0,a,u_fullSize).rgb,y=kfg_tap(1,b,u_fullSize).rgb;
    if(lost || diff(x,y)>.048){
        if(diff(x,y)<.085)return false;
        ivec2 at=ivec2(p);
        return directReveal(p,a,b,here(0,at),here(1,at),x,y,result);
    }
    if(patchError(a,b,1.)>.17)return false;
    vec2 va=p+u_t*optical,vb=p-(1.-u_t)*optical;
    if(!inside(va)||!inside(vb)||diff(kfg_tap(0,va,u_fullSize).rgb,kfg_tap(1,vb,u_fullSize).rgb)<.12)return false;
    result=mix(x,y,u_t);
    return true;
}
#endif
