// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <ctime>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

// Local, same-uid SEQPACKET. A fixed-size grid of depth, sparse luma and
// optional motion samples. No cross-process pointers or Vulkan handles.
namespace EclipseDirect {
constexpr uint32_t Magic=0x45440102, W=192,H=120,Count=3;
constexpr uint64_t Expire=130000000;
struct Hello { uint32_t magic,app,w,h; };
struct Packet {
    Hello view;
    uint64_t serial, ns;
    uint32_t clear, motion;
    // R:G = 16-bit proximity (monotone in |depth-clear|), B = colour
    // witness Y, A = 0 for unreliable local geometry or 255 for support.
    uint8_t cells[H][W][4];
    // Optional raw RG16F sample per 2x2 grid. Sent only when present.
    uint8_t velocity[H/2][W/2][4];
};
static_assert(sizeof(Packet)==40+W*H*5);
inline uint64_t now(){
    timespec stamp{}; clock_gettime(CLOCK_MONOTONIC,&stamp);
    return uint64_t(stamp.tv_sec)*1000000000+stamp.tv_nsec;
}
inline void drop(int &fd){ if(fd>=0)close(fd);fd=-1; }
inline bool peer(int fd){
    ucred id{};socklen_t n=sizeof(id);
    return getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&id,&n)==0 && n==sizeof(id) && id.uid==geteuid();
}
inline int endpoint(uint32_t app,bool server){
    sockaddr_un a{};a.sun_family=AF_UNIX;
    int n=snprintf(a.sun_path+1,sizeof(a.sun_path)-1,"kedavra.direct1.%u.%u",unsigned(geteuid()),app);
    socklen_t len=offsetof(sockaddr_un,sun_path)+1+n;
    int fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if(fd<0)return -1;
    auto *addr=reinterpret_cast<sockaddr*>(&a);
    if(server ? (bind(fd,addr,len)!=0 || listen(fd,2)!=0)
              : (connect(fd,addr,len)!=0 || !peer(fd)))drop(fd);
    return fd;
}
struct Client {
    int fd=-1;
    Hello view{};
    uint64_t retry=0;
    ~Client(){drop(fd);}
    bool ready(uint32_t app){
        if(!app)return false;
        if(fd<0){
            auto t=now();
            if(t<retry)return false;
            retry=t+350000000;
            fd=endpoint(app,false);
            view={};
            if(fd<0)return false;
        }
        Hello hello{};
        auto n=recv(fd,&hello,sizeof hello,MSG_DONTWAIT|MSG_TRUNC);
        if(n==sizeof hello && hello.app==app && hello.magic==Magic)view=hello;
        else if(n>=0 || (errno!=EAGAIN && errno!=EINTR)){drop(fd);view={};}
        return view.magic==Magic;
    }
    bool publish(const Packet &p){
        if(fd<0 || memcmp(&view,&p.view,sizeof view))return false;
        size_t bytes=p.motion?sizeof p:offsetof(Packet,velocity);
        auto n=send(fd,&p,bytes,MSG_NOSIGNAL|MSG_DONTWAIT);
        if(n<0 && errno!=EAGAIN && errno!=EINTR)drop(fd);
        return n==ssize_t(bytes);
    }
};
// A missing witness must also stop the cost of recording copies.
// Evaluate completed pairs, never use elapsed CPU time as GPU time.
struct Budget {
    uint32_t app=0;
    uint64_t until=0,base=0,hits=0,packets=0,pauses=0;
    uint32_t select(uint32_t game,uint64_t t,uint64_t checked,uint64_t matched,uint64_t received,bool pressure){
        if(!game || game!=app){
            app=game;until=0;base=checked;hits=matched;packets=received;
        }
        if(!game)return 0;
        if(t<until)return 0;
        if(matched>hits){
            base=checked;hits=matched;packets=received;
        }
        if(checked-base>=24 || received-packets>=96 || (pressure && received>packets)){
            until=t+(pressure?1000000000ull:5000000000ull);
            base=checked;hits=matched;packets=received;++pauses;
            return 0;
        }
        return game;
    }
};
class Server {
    int fd=-1,client=-1;
    Hello view{};
    Packet data[Count]{},temp{};
    uint64_t retry=0,opened=0,latest=0,lastRx=0;
    unsigned head=0,n=0;
    void reset(){drop(client);head=n=0;latest=0;}
public:
    uint64_t packets=0,invalid=0;
    ~Server(){reset();drop(fd);}
    bool online()const{return client>=0;}
    void update(uint32_t app,uint32_t w,uint32_t h){
        if(w<W || h<H || w>1920 || h>1200)app=0;
        if(view.app!=app || w!=view.w || h!=view.h){
            reset();drop(fd);retry=0;view={Magic,app,w,h};
        }
        if(!app)return;
        auto t=now();
        if(fd<0 && t>=retry){fd=endpoint(app,true);retry=t+1000000000;}
        if(fd<0)return;
        if(client<0){
            client=accept4(fd,nullptr,nullptr,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if(client<0)return;
            if(!peer(client)||send(client,&view,sizeof view,MSG_NOSIGNAL|MSG_DONTWAIT)!=sizeof view){reset();return;}
            lastRx=opened=t;
        }
        for(unsigned i=0;i<5;i++){
            auto bytes=recv(client,&temp,sizeof temp,MSG_DONTWAIT|MSG_TRUNC);
            if(bytes<0 && (errno==EAGAIN || errno==EINTR))break;
            if(bytes<=0){reset();return;}
            auto stamp=now();
            if(bytes!=ssize_t(temp.motion?sizeof temp:offsetof(Packet,velocity)) || memcmp(&temp.view,&view,sizeof view) ||
               temp.clear>1 || temp.motion>1 || temp.serial<=latest ||
               temp.ns<opened || temp.ns>stamp || stamp-temp.ns>Expire){
                ++invalid;continue;
            }
            if(n && temp.clear!=data[(head+Count-1)%Count].clear)n=0;
            data[head]=temp;head=(head+1)%Count;if(n<Count)++n;
            latest=temp.serial;lastRx=t; ++packets;
        }
        // Relinquish a connection from a launcher or splash that never
        // produced a usable depth map so the actual game can connect.
        if(t-lastRx>2000000000ull)reset();
    }
    // Newest-first, without trusting presentation order as frame identity.
    unsigned available(uint32_t w,uint32_t h)const{
        if(w!=view.w || h!=view.h)return 0;
        auto stamp=now();unsigned k=0;
        while(k<n && stamp-data[(head+Count-1-k)%Count].ns<=Expire)++k;
        return k;
    }
    bool motion()const{return n && data[(head+Count-1)%Count].motion;}
    void copy(void *dst,unsigned count,bool velocities=false)const{
        auto *p=static_cast<uint8_t*>(dst);
        constexpr auto bytes=sizeof(temp.cells);
        for(unsigned i=0;i<count;i++)memcpy(p+bytes*i,data[(head+Count-1-i)%Count].cells,bytes);
        memset(p+bytes*count,0,bytes*(Count-count));
        if(velocities)for(unsigned i=0;i<Count;i++){
            const Packet &src=data[(head+Count-1-i)%Count];
            auto *out=p+bytes*Count+i*sizeof(src.velocity);
            if(i<count && src.motion)memcpy(out,src.velocity,sizeof(src.velocity));
            else memset(out,0,sizeof(src.velocity));
        }
    }
};
}
