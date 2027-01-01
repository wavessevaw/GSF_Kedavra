// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kfg_intent.hpp"
#include <atomic>
#include <cerrno>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <fcntl.h>
#include <libudev.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

// Read one standardised gamepad. Never grab a device or send input.
// Discovery, capability queries and hotplug run outside the compositor.
struct KfgPad {
    enum Source { Idle, Absent, Denied, Ambiguous, Physical, Virtual };
    static const char *label(Source s) {
        const char *names[]={"off","unavailable","denied","ambiguous","gamepad","virtual"};
        return names[s];
    }
    struct Device {
        int fd=-1;
        Source source=Absent;
        unsigned codes[6]={ABS_RX,ABS_RY,ABS_X,ABS_Y,ABS_Z,ABS_RZ};
        input_absinfo limits[6]{};
        KfgIntent::Pad staging{},current{};
        bool dirty=false, monotonic=false;
        uint64_t partialSince=0;
        void axis(int i,int v){
            auto &a=limits[i];
            if(a.maximum<=a.minimum)return;
            double f=double(v)-a.minimum;
            float norm=float(std::clamp(f/(double(a.maximum)-a.minimum),0.,1.));
            if(i<4)staging.axis[i]=norm*2.f-1.f;
            else if(i==4)staging.lt=norm;
            else staging.rt=norm;
        }
        bool event(const input_event &e){
            if(e.type==EV_SYN && e.code==SYN_DROPPED)return false;
            if(e.type==EV_ABS)for(int i=0;i<6;i++)if(e.code==codes[i]){
                dirty=true;
                axis(i,e.value);
            }
            if(e.type==EV_SYN && e.code==SYN_REPORT){
                current=staging;
                dirty=false;partialSince=0;
            }
            return true;
        }
        bool readPad(KfgIntent::Pad &out,KfgIntent *model=nullptr,uint64_t now=0,uint64_t *finished=nullptr){
            // Preserve SYN_REPORT boundaries, including a release and
            // restart between paints. Only accept this FD's monotonic
            // events inside the last observed display interval.
            uint64_t after=model && model->count?model->back(0).stamp:now;
            // Keep a split report private for at most one short interval.
            // Never promote half an axis pair, even on a silent controller.
            if(partialSince && (now<partialSince || now-partialSince>32*KfgIntent::ms))return false;
            if(finished)*finished=now;
            input_event buf[64];
            for(int batch=0;batch<4;batch++){
                ssize_t n=read(fd,buf,sizeof(buf));
                if(n<0 && errno==EINTR)continue;
                if(n<0 && errno==EAGAIN){
                    out=current;
                    if(dirty && !partialSince)partialSince=now;
                    return !dirty || (monotonic && now!=0);
                }
                if(n<=0 || n%sizeof(*buf))return false;
                // An event can arrive between paint start and the drain.
                // Timestamp the completed read, never backdate it to paint.
                if(finished && monotonic){
                    timespec ts{};
                    if(!clock_gettime(CLOCK_MONOTONIC,&ts)){
                        now=uint64_t(ts.tv_sec)*1000000000ull+uint64_t(ts.tv_nsec);
                        *finished=now;
                    }
                }
                for(size_t i=0;i<size_t(n)/sizeof(*buf);i++){
                    const auto &ev=buf[i];
                    bool complete=dirty && ev.type==EV_SYN && ev.code==SYN_REPORT;
                    if(!event(ev))return false;
                    if(!complete || !monotonic || !model || after>=now)continue;
                    uint64_t stamp=uint64_t(ev.input_event_sec)*1000000000ull+
                                   uint64_t(ev.input_event_usec)*1000ull;
                    if(stamp>after && stamp<now && now-stamp<=65*KfgIntent::ms){
                        model->sample(stamp,current);
                        after=stamp;
                    }
                }
            }
            return false; // overflow or backlog: reacquire an absolute snapshot
        }
        void closePad(){if(fd>=0)close(fd);fd=-1;}
        bool init(const char *node,bool virt) {
            fd=open(node,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
            if(fd<0){if(errno==EACCES || errno==EPERM)source=Denied;return false;}
            // Restrict only this reader's evdev queue. Don't consume buttons.
            uint64_t skipped[(KEY_CNT+63)/64]{};
            input_mask mask{EV_KEY,sizeof(skipped),reinterpret_cast<uintptr_t>(skipped)};
            if(ioctl(fd,EVIOCSMASK,&mask)<0){closePad();return false;}
            int clockId=CLOCK_MONOTONIC;
            monotonic=ioctl(fd,EVIOCSCLOCKID,&clockId)==0;
            // Native hid-steam exposes the Deck triggers as HAT2Y/X.
            // Steam Input's virtual Xbox device uses Z/RZ.
            input_id id{};
            if(ioctl(fd,EVIOCGID,&id)==0 && id.vendor==0x28de &&
               !virt && id.product==0x1205){
                codes[4]=ABS_HAT2Y;
                codes[5]=ABS_HAT2X;
            }
            for(int i=0;i<6;i++){
                auto &a=limits[i];
                if(ioctl(fd,EVIOCGABS(codes[i]),&a)<0 || a.maximum<=a.minimum){
                    if(i>=2)continue;
                    closePad();return false;
                }
                axis(i,a.value);
            }
            current=staging;
            source=virt?Virtual:Physical;
            return true;
        }
    };
    static Device discover(udev *ctx){
        Device selected;
        udev_enumerate *scan=udev_enumerate_new(ctx);
        if(!scan)return selected;
        int rank=0;
        bool denied=false;
        udev_enumerate_add_match_subsystem(scan,"input");
        udev_enumerate_add_match_sysname(scan,"event*");
        udev_enumerate_add_match_property(scan,"ID_INPUT_JOYSTICK","1");
        if(udev_enumerate_scan_devices(scan)>=0){
            udev_list_entry *item=nullptr;
            udev_list_entry_foreach(item,udev_enumerate_get_list_entry(scan)){
                const char *path=udev_list_entry_get_name(item);
                udev_device *dev=udev_device_new_from_syspath(ctx,path);
                if(!dev)continue;
                const char *node=udev_device_get_devnode(dev);
                const char *joy=udev_device_get_property_value(dev,"ID_INPUT_JOYSTICK");
                bool virt=std::strstr(path,"/devices/virtual/input/")!=nullptr;
                int score=virt?2:1;
                Device next;
                if(node && !std::strncmp(node,"/dev/input/event",16) &&
                   joy && !std::strcmp(joy,"1") && !udev_device_get_property_value(dev,"ID_INPUT_KEYBOARD") &&
                   score>=rank && next.init(node,virt)){
                    selected.closePad();
                    if(rank==score){
                        next.closePad();selected.source=Ambiguous;
                    }else{
                        selected=next;rank=score;
                    }
                }
                denied|=next.source==Denied;
                udev_device_unref(dev);
            }
        }
        udev_enumerate_unref(scan);
        if(!rank && denied)selected.source=Denied;
        return selected;
    }

    std::mutex guard;
    Device device;
    uint64_t generation=0, seen=0;
    int signalFd=-1;
    pthread_t worker{};
    std::atomic<bool> active{false},stop{false};
    Source status=Idle;
    bool started=false,failed=false;

    void wake(){
        uint64_t one=1;
        while(write(signalFd,&one,sizeof(one))<0 && errno==EINTR){}
    }
    void run(){
        // Do not inherit a real-time compositor policy for udev work.
        sched_param normal{};
        pthread_setschedparam(pthread_self(),SCHED_OTHER,&normal);
        udev *ctx=udev_new();
        if(!ctx)return;
        auto *monitor=udev_monitor_new_from_netlink(ctx,"udev");
        int watch=-1;
        if(monitor && udev_monitor_filter_add_match_subsystem_devtype(monitor,"input",nullptr)==0 &&
           udev_monitor_enable_receiving(monitor)==0)watch=udev_monitor_get_fd(monitor);
        bool connected=false;
        while(!stop.load()){
            pollfd fds[]={{signalFd,POLLIN,0},{watch,POLLIN,0}};
            bool on=active.load();
            int result=poll(fds,on?2:1,on && !connected?4000:-1);
            if(result<0 && errno==EINTR)continue;
            if(result<0 || stop.load())break;
            if(fds[0].revents&POLLIN){
                uint64_t ignore;
                while(read(signalFd,&ignore,sizeof(ignore))<0 && errno==EINTR){}
            }
            if(fds[1].revents&(POLLERR|POLLNVAL|POLLHUP))watch=-1;
            if(fds[1].revents&POLLIN)
                while(auto *d=udev_monitor_receive_device(monitor))udev_device_unref(d);
            Device next;
            if(active.load())next=discover(ctx);
            connected=next.fd>=0;
            std::lock_guard<std::mutex> lock(guard);
            device.closePad();
            device=next;
            ++generation;
        }
        if(monitor)udev_monitor_unref(monitor);
        udev_unref(ctx);
    }
    void enable(bool on){
        if(!on)status=Idle;
        if(active.load()==on || failed)return;
        if(on && !started){
            signalFd=eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC);
            started=signalFd>=0 && !pthread_create(&worker,nullptr,[](void *p)->void*{
                static_cast<KfgPad*>(p)->run();
                return nullptr;
            },this);
            if(!started){failed=true;status=Absent;return;}
        }
        active.store(on);
        wake();
    }
    void sample(KfgIntent &model,uint64_t now){
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if(!active.load()){model.clear();return;}
        if(!lock){model.clear();return;} // a device transition must not reuse a pending correction
        if(seen!=generation){model.clear();seen=generation;}
        status=device.source;
        if(device.fd<0){model.clear();return;}
        KfgIntent::Pad pad;
        uint64_t finished=now;
        if(!device.readPad(pad,&model,now,&finished)){
            device.closePad();
            status=device.source=Absent;
            model.clear();wake();return;
        }
        model.sample(finished,pad);
    }
    ~KfgPad(){
        if(started){stop.store(true);wake();pthread_join(worker,nullptr);}
        device.closePad();
        if(signalFd>=0)close(signalFd);
    }
};
