// SPDX-License-Identifier: GPL-3.0-or-later
// Explicit, process-local layer. Record a read-only snapshot at the store
// boundary, before later commands can recycle either attachment.
#define VK_NO_PROTOTYPES
#include <vulkan/vk_layer.h>
#include "../gamescope/src/kfg/kfg_direct.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <atomic>

namespace {
using namespace EclipseDirect;
using Guard=std::lock_guard<std::mutex>;
template<class K,class V> using Map=std::unordered_map<K,V>;
struct Instance {
    VkInstance handle;
    PFN_vkGetInstanceProcAddr next;
    PFN_GetPhysicalDeviceProcAddr phys;
    PFN_vkDestroyInstance destroy;
};
struct Device;
std::mutex objects;
Map<void*,Instance> instances;
Map<void*,Device*> devices;
void *key(const void *h){void *v;memcpy(&v,h,sizeof v);return v;}
Instance instance(const void *h){Guard g(objects);return instances.at(key(h));}
Device &device(const void *h){Guard g(objects);return *devices.at(key(h));}
bool color(VkFormat f){
    return f==VK_FORMAT_B8G8R8A8_UNORM || f==VK_FORMAT_B8G8R8A8_SRGB ||
           f==VK_FORMAT_R8G8B8A8_UNORM || f==VK_FORMAT_R8G8B8A8_SRGB;
}
bool combined(VkFormat f){return f==VK_FORMAT_D32_SFLOAT_S8_UINT || f==VK_FORMAT_D24_UNORM_S8_UINT;}
bool depth(VkFormat f){return combined(f) || f==VK_FORMAT_D32_SFLOAT || f==VK_FORMAT_D16_UNORM;}
struct Image {VkImage id{}; VkFormat format{}; uint32_t w=0,h=0;};
struct Pair {
    Image rgb,z;
    VkImageLayout cLayout{},zLayout{};
    uint32_t clear=0;
    Image velocity{};
    VkImageLayout layout{};
};
struct Pass {
    uint32_t c,z;
    VkImageLayout cLayout,zLayout;
    uint32_t motion=VK_ATTACHMENT_UNUSED;
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
};
struct Slot {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkDeviceSize capacity=0;
    VkFence done{};
    uint8_t *map=nullptr;
    enum Phase { Free,Recorded,Submitting,Pending,Reading,Lost } phase=Free;
    Pair pair;
    uint64_t serial=0,stamp=0;
};
struct Commands {
    VkCommandPool pool{};
    bool primary=false,once=false;
    Pair current;
    Slot *recorded=nullptr;
    void reset(){if(recorded)recorded->phase=Slot::Free;recorded=nullptr;once=false;current={};}
};
#define API(X) X(CreateImage) X(DestroyImage) X(CreateImageView) X(DestroyImageView) \
 X(CreateSwapchainKHR) X(GetSwapchainImagesKHR) X(DestroySwapchainKHR) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) X(FreeCommandBuffers) \
 X(BeginCommandBuffer) X(ResetCommandBuffer) X(CmdBeginRendering) X(CmdEndRendering) \
 X(CmdBeginRenderingKHR) X(CmdEndRenderingKHR) X(CreateRenderPass) X(CreateRenderPass2) X(CreateRenderPass2KHR) \
 X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) \
 X(CmdBeginRenderPass2) X(CmdEndRenderPass2) X(CmdBeginRenderPass2KHR) X(CmdEndRenderPass2KHR) \
 X(QueueSubmit) X(QueueSubmit2) X(QueueSubmit2KHR) X(DestroyDevice)
#define INTERNAL(X) X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) \
 X(MapMemory) X(UnmapMemory) X(FreeMemory) X(DestroyBuffer) X(CreateFence) X(ResetFences) X(DestroyFence) \
 X(WaitForFences) X(CmdPipelineBarrier) X(CmdCopyImageToBuffer)
struct Device {
    VkDevice h{};
    PFN_vkGetDeviceProcAddr next;
#define MEMBER(name) PFN_vk##name name{};
    API(MEMBER)
    INTERNAL(MEMBER)
#undef MEMBER
    VkPhysicalDeviceMemoryProperties mem{};
    uint32_t app=0;
    std::mutex lock;
    Client client;
    struct Swap {Image prototype; std::unordered_set<VkImage> acquired;};
    Map<VkSwapchainKHR,Swap> swaps;
    Map<VkImage,Image> images;
    Map<VkImageView,Image> views;
    Map<VkRenderPass,Pass> passes;
    struct Views { VkImageView v[16];uint32_t n; };
    Map<VkFramebuffer,Views> frames;
    std::unordered_set<VkCommandPool> pools;
    Map<VkCommandBuffer,Commands> cmds;
    Slot slots[3]{};
    uint64_t serial=0;
    bool stop=false,disable=false;
    std::thread worker;
    std::condition_variable cv;
    Packet pkt{};
    void release(Slot &s){
        if(s.map)UnmapMemory(h,s.memory);
        if(s.buffer)DestroyBuffer(h,s.buffer,nullptr);
        if(s.memory)FreeMemory(h,s.memory,nullptr);
        if(s.done)DestroyFence(h,s.done,nullptr);
        s={};
    }
    bool reserve(Slot &s,VkDeviceSize bytes){
        if(s.capacity>=bytes)return true;
        release(s);
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size=bytes;b.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if(CreateBuffer(h,&b,nullptr,&s.buffer)!=VK_SUCCESS)return false;
        VkMemoryRequirements req{};GetBufferMemoryRequirements(h,s.buffer,&req);
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        a.allocationSize=req.size;
        constexpr uint32_t needed=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|
                                 VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        for(;a.memoryTypeIndex<mem.memoryTypeCount;++a.memoryTypeIndex)
            if((req.memoryTypeBits&(1u<<a.memoryTypeIndex)) &&
              (mem.memoryTypes[a.memoryTypeIndex].propertyFlags&needed)==needed)break;
        if(a.memoryTypeIndex>=mem.memoryTypeCount || AllocateMemory(h,&a,nullptr,&s.memory)!=VK_SUCCESS ||
            BindBufferMemory(h,s.buffer,s.memory,0)!=VK_SUCCESS ||
            MapMemory(h,s.memory,0,VK_WHOLE_SIZE,0,reinterpret_cast<void**>(&s.map))!=VK_SUCCESS)return false;
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if(CreateFence(h,&info,nullptr,&s.done)!=VK_SUCCESS)return false;
        s.capacity=bytes;
        return true;
    }
    // A copy is eligible only inside a single-use primary. Restore both
    // layouts in the same command buffer, including subresource scope.
    void finish(VkCommandBuffer cmd){
        Guard g(lock);
        auto it=cmds.find(cmd);
        if(it==cmds.end())return;
        auto &c=it->second;
        Pair p=c.current;c.current={};
        if(!p.z.id || !c.once || c.recorded || disable || !client.ready(app) ||
           client.view.w!=p.z.w || client.view.h!=p.z.h)return;
        for(auto &s:slots)if(s.phase==Slot::Free){
            VkDeviceSize plane=VkDeviceSize(p.z.w)*p.z.h*4;
            unsigned imagesToRead=p.velocity.id?3:2;
            if(!reserve(s,imagesToRead*plane)){release(s);disable=true;return;}
            if(!worker.joinable()){
                try {worker=std::thread([this]{run();});}
                catch(...){disable=true;return;}
            }
            s.phase=Slot::Recorded;s.pair=p;c.recorded=&s;
            VkImageMemoryBarrier barriers[3]{};
            for(unsigned i=0;i<imagesToRead;++i){
                auto &b=barriers[i];b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                b.image=i==2?p.velocity.id:i?p.z.id:p.rgb.id;
                b.oldLayout=i==2?p.layout:i?p.zLayout:p.cLayout;b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                b.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
                b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
                b.subresourceRange={i==1?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                if(i==1 && combined(p.z.format))b.subresourceRange.aspectMask|=VK_IMAGE_ASPECT_STENCIL_BIT;
            }
            CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,
                               0,nullptr,0,nullptr,imagesToRead,barriers);
            for(unsigned i=0;i<imagesToRead;++i){
                auto &b=barriers[i];
                VkBufferImageCopy copy{};
                copy.bufferOffset=i*plane;
                copy.imageSubresource={i==1?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                copy.imageExtent={p.z.w,p.z.h,1};
                CmdCopyImageToBuffer(cmd,b.image,b.newLayout,s.buffer,1,&copy);
                std::swap(b.oldLayout,b.newLayout);
                std::swap(b.srcAccessMask,b.dstAccessMask);
            }
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
            CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,
                               0,1,&host,0,nullptr,imagesToRead,barriers);
            return;
        }
    }
    // Never submit or wait on an application's semaphore or fence.
    void submit(VkQueue queue,Slot **jobs,unsigned n,VkResult status){
        if(!n)return;
        // A fence with no additional work covers all earlier submissions
        // on this queue. Never wait here. A failed submit quarantines slots.
        auto result=status==VK_SUCCESS?QueueSubmit(queue,0,nullptr,jobs[0]->done):status;
        Guard g(lock);
        for(unsigned i=0;i<n;++i){
            auto &s=*jobs[i];
            s.phase=result==VK_SUCCESS?Slot::Pending:Slot::Lost;
            s.stamp=now();s.serial=++serial;
        }
        // Mark earlier slots with the same batch number in 'batch'.
        for(unsigned i=0;i<n;++i)batch[jobs[i]-slots]=jobs[0];
        cv.notify_one();
    }
    Slot *batch[3]{};
    void run(){
        std::unique_lock<std::mutex> g(lock);
        for(;;){
            Slot *first=nullptr;
            for(auto &s:slots)if(s.phase==Slot::Pending && (!first || s.serial<first->serial))first=&s;
            if(!first){if(stop)return;pthread_cond_wait(cv.native_handle(),g.mutex()->native_handle());continue;}
            Slot *root=batch[first-slots];
            auto fence=root->done;
            g.unlock();
            auto result=WaitForFences(h,1,&fence,VK_TRUE,8000000);
            if(result==VK_TIMEOUT){g.lock();continue;}
            if(result==VK_SUCCESS)result=ResetFences(h,1,&fence);
            g.lock();
            for(auto &s:slots)if(s.phase==Slot::Pending && batch[&s-slots]==root)s.phase=Slot::Reading;
            // Keep the entire batch owned until all readbacks have finished.
            for(auto &s:slots)if(s.phase==Slot::Reading && result==VK_SUCCESS && !stop && now()-s.stamp<Expire){
                g.unlock();bool ok=pack(s);g.lock();
                if(ok)client.publish(pkt);
            }
            for(auto &s:slots)if(s.phase==Slot::Reading)s.phase=result==VK_SUCCESS?Slot::Free:Slot::Lost;
        }
    }
    bool pack(const Slot &s){
        const auto &p=s.pair;
        unsigned w=p.z.w,hgt=p.z.h;
        pkt.view={Magic,app,w,hgt};pkt.serial=s.serial;pkt.ns=s.stamp;pkt.clear=p.clear;pkt.motion=p.velocity.id?1:0;
        const uint8_t *base=s.map+w*hgt*4;
        bool bg=p.rgb.format==VK_FORMAT_B8G8R8A8_UNORM||p.rgb.format==VK_FORMAT_B8G8R8A8_SRGB;
        auto sample=[&](uint32_t at){
            float d;
            if(p.z.format==VK_FORMAT_D16_UNORM){uint16_t v;memcpy(&v,base+2*at,2);d=v*(1.f/65535.f);}
            else if(p.z.format==VK_FORMAT_D24_UNORM_S8_UINT){
                uint32_t v;memcpy(&v,base+4*at,4);d=(v&0xffffffu)*(1.f/16777215.f);
            }else memcpy(&d,base+4*at,4);
            return d>=0 && d<=1 ? std::abs(d-float(p.clear)) : -1.f;
        };
        uint32_t lo=65535,hi=0,support=0;
        for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){
            unsigned a=(2*x+1)*w/(W*2),b=(2*y+1)*hgt/(H*2),i=b*w+a;
            auto &dst=pkt.cells[y][x];
            if(pkt.motion && !(x&1) && !(y&1))
                memcpy(pkt.velocity[y/2][x/2],s.map+8*w*hgt+4*i,4);
            auto c=s.map+4*i;
            dst[2]=(54*c[bg?2:0]+183*c[1]+19*c[bg?0:2]+128)>>8;
            float v=sample(i);
            if(v<0)return false;
            uint32_t z=uint32_t(std::sqrt(v)*65535.f+.5f);
            dst[0]=z>>8;dst[1]=z&255;
            // Reject footprints crossing a discontinuity instead of
            // interpolating a synthetic surface between the two depths.
            float tol=.000015f+.10f*v;
            bool valid=a && a+1<w && b && b+1<hgt &&
                std::abs(sample(i-1)-v)<tol && std::abs(sample(i+1)-v)<tol &&
                std::abs(sample(i-w)-v)<tol && std::abs(sample(i+w)-v)<tol;
            dst[3]=valid?255:0;
            if(valid){lo=std::min(lo,z);hi=std::max(hi,z);++support;}
        }
        return hi>lo+24 && support>W*H/5;
    }
};
using Alloc=const VkAllocationCallbacks*;
// Only track swapchains already created for transfer reads. Never
// change image usage, presentation mode, acquisition or wait semaphores.
VkResult CreateSwapchainKHR(VkDevice h,const VkSwapchainCreateInfoKHR *p,Alloc a,VkSwapchainKHR *out){
    auto &d=device(h);auto r=d.CreateSwapchainKHR(h,p,a,out);
    if(r==VK_SUCCESS && d.app && !p->flags && p->imageArrayLayers==1 &&
       color(p->imageFormat) && (p->imageUsage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
       (p->imageUsage&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)){
        Guard g(d.lock);
        d.swaps[*out].prototype={VK_NULL_HANDLE,p->imageFormat,p->imageExtent.width,p->imageExtent.height};
    }
    return r;
}
VkResult GetSwapchainImagesKHR(VkDevice h,VkSwapchainKHR chain,uint32_t *n,VkImage *out){
    auto &d=device(h);auto r=d.GetSwapchainImagesKHR(h,chain,n,out);
    if(out && (r==VK_SUCCESS || r==VK_INCOMPLETE)){
        Guard g(d.lock);auto it=d.swaps.find(chain);
        if(it!=d.swaps.end())for(uint32_t i=0;i<*n;i++){
            auto rec=it->second.prototype;rec.id=out[i];d.images[out[i]]=rec;
            it->second.acquired.insert(out[i]);
        }
    }
    return r;
}
void DestroySwapchainKHR(VkDevice h,VkSwapchainKHR swap,Alloc a){
    auto &d=device(h);
    {Guard g(d.lock);auto it=d.swaps.find(swap);
        if(it!=d.swaps.end()){
            for(auto im:it->second.acquired)d.images.erase(im);
            d.swaps.erase(it);
        }
    }
    d.DestroySwapchainKHR(h,swap,a);
}
VkResult CreateImage(VkDevice h,const VkImageCreateInfo *p,Alloc a,VkImage *out){
    auto &d=device(h);auto r=d.CreateImage(h,p,a,out);
    if(r==VK_SUCCESS && d.app && (depth(p->format)||color(p->format)||p->format==VK_FORMAT_R16G16_SFLOAT) &&
       p->imageType==VK_IMAGE_TYPE_2D && p->samples==VK_SAMPLE_COUNT_1_BIT &&
       p->arrayLayers==1 && p->extent.width>=W && p->extent.height>=H &&
       p->extent.width<=1920 && p->extent.height<=1200 &&
       !(p->flags&~(VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT|VK_IMAGE_CREATE_EXTENDED_USAGE_BIT)) &&
       (p->usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
       (p->usage&(depth(p->format)?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))){
        Guard g(d.lock);
        d.images[*out]={*out,p->format,p->extent.width,p->extent.height};
    }
    return r;
}
void DestroyImage(VkDevice h,VkImage im,Alloc a){
    auto &d=device(h);{Guard g(d.lock);d.images.erase(im);}d.DestroyImage(h,im,a);
}
VkResult CreateImageView(VkDevice h,const VkImageViewCreateInfo *p,Alloc a,VkImageView *out){
    auto &d=device(h);auto r=d.CreateImageView(h,p,a,out);
    auto &sub=p->subresourceRange;
    if(r==VK_SUCCESS && p->viewType==VK_IMAGE_VIEW_TYPE_2D && !sub.baseMipLevel && !sub.baseArrayLayer){
        Guard g(d.lock);auto it=d.images.find(p->image);
        if(it!=d.images.end() && p->format==it->second.format)d.views[*out]=it->second;
    }
    return r;
}
void DestroyImageView(VkDevice h,VkImageView v,Alloc a){
    auto &d=device(h);{Guard g(d.lock);d.views.erase(v);}d.DestroyImageView(h,v,a);
}
VkResult CreateCommandPool(VkDevice h,const VkCommandPoolCreateInfo *p,Alloc a,VkCommandPool *out){
    auto &d=device(h);auto r=d.CreateCommandPool(h,p,a,out);
    if(r==VK_SUCCESS && d.app && !(p->flags&VK_COMMAND_POOL_CREATE_PROTECTED_BIT)){
        Guard g(d.lock); d.pools.insert(*out);
    }
    return r;
}
void resetPool(Device &d,VkCommandPool pool,bool destroy){
    Guard g(d.lock);
    if(destroy)d.pools.erase(pool);
    for(auto it=d.cmds.begin();it!=d.cmds.end();){
        if(it->second.pool==pool){
            it->second.reset();
            if(destroy){it=d.cmds.erase(it);continue;}
        }
        ++it;
    }
}
void DestroyCommandPool(VkDevice h,VkCommandPool pool,Alloc a){
    auto &d=device(h);resetPool(d,pool,true);d.DestroyCommandPool(h,pool,a);
}
VkResult ResetCommandPool(VkDevice h,VkCommandPool pool,VkCommandPoolResetFlags f){
    auto &d=device(h);auto r=d.ResetCommandPool(h,pool,f);if(r==VK_SUCCESS)resetPool(d,pool,false);
    return r;
}
VkResult AllocateCommandBuffers(VkDevice h,const VkCommandBufferAllocateInfo *p,VkCommandBuffer *out){
    auto &d=device(h);auto r=d.AllocateCommandBuffers(h,p,out);
    if(r==VK_SUCCESS && p->level==VK_COMMAND_BUFFER_LEVEL_PRIMARY){
        Guard g(d.lock);if(d.pools.count(p->commandPool))
        for(uint32_t i=0;i<p->commandBufferCount;i++)d.cmds[out[i]]=Commands{p->commandPool,true};
    }
    return r;
}
void FreeCommandBuffers(VkDevice h,VkCommandPool pool,uint32_t n,const VkCommandBuffer *p){
    auto &d=device(h);
    {Guard g(d.lock);for(unsigned i=0;i<n;++i){
        auto it=d.cmds.find(p[i]);if(it!=d.cmds.end()){it->second.reset();d.cmds.erase(it);}
    }}
    d.FreeCommandBuffers(h,pool,n,p);
}
VkResult BeginCommandBuffer(VkCommandBuffer cb,const VkCommandBufferBeginInfo *p){
    auto &d=device(cb);auto r=d.BeginCommandBuffer(cb,p);
    if(r==VK_SUCCESS){
        Guard g(d.lock);auto it=d.cmds.find(cb);
        if(it!=d.cmds.end()){
            it->second.reset();it->second.once=p->flags==VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        }
    }
    return r;
}
VkResult ResetCommandBuffer(VkCommandBuffer cb,VkCommandBufferResetFlags flags){
    auto &d=device(cb);auto r=d.ResetCommandBuffer(cb,flags);
    if(r==VK_SUCCESS){Guard g(d.lock);auto it=d.cmds.find(cb);if(it!=d.cmds.end())it->second.reset();}
    return r;
}
bool writableLayout(VkImageLayout l,bool z){
    if(l==VK_IMAGE_LAYOUT_GENERAL || l==VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL)return true;
    return z?(l==VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL || l==VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
            : l==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}
void consider(Device &d,VkCommandBuffer cb,VkRect2D area,VkImageView rgb,VkImageView z,
              VkImageLayout cLayout,VkImageLayout zLayout,float clear){
    if(area.offset.x||area.offset.y || !(clear==0 || clear==1))return;
    auto it=d.cmds.find(cb);if(it==d.cmds.end() || !it->second.once || it->second.recorded)return;
    auto c=d.views.find(rgb),v=d.views.find(z);
    if(c==d.views.end()||v==d.views.end())return;
    auto &x=c->second,&y=v->second;
    if(x.w!=area.extent.width || x.h!=area.extent.height || y.w!=x.w || y.h!=x.h ||
       !color(x.format)||!depth(y.format))return;
    if(combined(y.format) && (zLayout==VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL ||
        zLayout==VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL))return;
    it->second.current={x,y,cLayout,zLayout,uint32_t(clear)};
}
void motion(Device &d,VkCommandBuffer cb,VkImageView view,VkImageLayout layout){
    auto it=d.cmds.find(cb);
    auto v=d.views.find(view);
    if(it==d.cmds.end() || v==d.views.end() || v->second.format!=VK_FORMAT_R16G16_SFLOAT)return;
    auto &pair=it->second.current;
    if(pair.z.w==v->second.w && pair.z.h==v->second.h){
        pair.velocity=v->second;pair.layout=layout;
    }
}
void beginDynamic(Device &d,VkCommandBuffer cb,const VkRenderingInfo *p){
    if(p->pNext || (p->flags&~VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT) || p->viewMask || p->layerCount!=1 || !p->pDepthAttachment ||
       !p->colorAttachmentCount || p->colorAttachmentCount>2)return;
    const auto *st=p->pStencilAttachment;
    if(st && (st->imageView!=p->pDepthAttachment->imageView ||
              st->imageLayout!=p->pDepthAttachment->imageLayout || st->resolveMode || st->pNext))return;
    Guard g(d.lock);
    unsigned idx=0;
    auto first=d.views.find(p->pColorAttachments[0].imageView);
    if(p->colorAttachmentCount==2 && first!=d.views.end() && first->second.format==VK_FORMAT_R16G16_SFLOAT)idx=1;
    auto &c=p->pColorAttachments[idx],&z=*p->pDepthAttachment;
    if(c.pNext||z.pNext || !c.imageView || !z.imageView ||
       c.resolveMode||z.resolveMode||c.storeOp!=VK_ATTACHMENT_STORE_OP_STORE ||
       z.storeOp!=VK_ATTACHMENT_STORE_OP_STORE || z.loadOp!=VK_ATTACHMENT_LOAD_OP_CLEAR ||
       !writableLayout(c.imageLayout,false)||!writableLayout(z.imageLayout,true))return;
    auto zv=d.views.find(z.imageView);
    if(zv!=d.views.end() && combined(zv->second.format) && !st)return;
    consider(d,cb,p->renderArea,c.imageView,z.imageView,c.imageLayout,z.imageLayout,z.clearValue.depthStencil.depth);
    if(p->colorAttachmentCount==2){
        auto &v=p->pColorAttachments[1-idx];
        if(!v.pNext && v.imageView && !v.resolveMode && v.storeOp==VK_ATTACHMENT_STORE_OP_STORE &&
           writableLayout(v.imageLayout,false))motion(d,cb,v.imageView,v.imageLayout);
    }
}
#define RENDER(s) \
void CmdBeginRendering##s(VkCommandBuffer cb,const VkRenderingInfo *p){ \
    auto &d=device(cb);beginDynamic(d,cb,p);d.CmdBeginRendering##s(cb,p); } \
void CmdEndRendering##s(VkCommandBuffer cb){auto &d=device(cb);d.CmdEndRendering##s(cb);d.finish(cb);}
RENDER()
RENDER(KHR)

template<class Info>void rememberPass(Device &d,const Info *p,VkRenderPass handle){
    if(!d.app || p->pNext || p->flags || p->subpassCount!=1)return;
    auto &s=p->pSubpasses[0];
    if(s.flags||s.inputAttachmentCount||!s.colorAttachmentCount||s.colorAttachmentCount>2 || s.pResolveAttachments || !s.pDepthStencilAttachment)return;
    if constexpr(std::is_same_v<Info,VkRenderPassCreateInfo2>){
        if(s.pNext||s.viewMask||s.pColorAttachments[0].pNext||s.pDepthStencilAttachment->pNext)return;
    }
    auto i=s.pColorAttachments[0].attachment,j=s.pDepthStencilAttachment->attachment;
    uint32_t mv=VK_ATTACHMENT_UNUSED;
    if(s.colorAttachmentCount==2){
        if constexpr(std::is_same_v<Info,VkRenderPassCreateInfo2>)if(s.pColorAttachments[1].pNext)return;
        mv=s.pColorAttachments[1].attachment;
        if(i<p->attachmentCount && p->pAttachments[i].format==VK_FORMAT_R16G16_SFLOAT)std::swap(i,mv);
    }
    if(i>=p->attachmentCount||j>=p->attachmentCount)return;
    auto &c=p->pAttachments[i],&z=p->pAttachments[j];
    if constexpr(std::is_same_v<Info,VkRenderPassCreateInfo2>)if(c.pNext||z.pNext)return;
    auto layout=[](VkImageLayout l,bool z){
        return writableLayout(l,z)||(!z && l==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)||l==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||
               l==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL || l==VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL ||
               (z && (l==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL||l==VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL));
    };
    if(c.flags||z.flags||c.samples!=VK_SAMPLE_COUNT_1_BIT || z.samples!=VK_SAMPLE_COUNT_1_BIT ||
       z.loadOp!=VK_ATTACHMENT_LOAD_OP_CLEAR || c.storeOp!=VK_ATTACHMENT_STORE_OP_STORE ||
       z.storeOp!=VK_ATTACHMENT_STORE_OP_STORE || !color(c.format)||!depth(z.format) ||
       !layout(c.finalLayout,false)||!layout(z.finalLayout,true))return;
    Pass pass{i,j,c.finalLayout,z.finalLayout};
    if(mv<p->attachmentCount){
        auto &m=p->pAttachments[mv];
        if(!m.flags && m.format==VK_FORMAT_R16G16_SFLOAT && layout(m.finalLayout,false) &&
           m.samples==VK_SAMPLE_COUNT_1_BIT && m.storeOp==VK_ATTACHMENT_STORE_OP_STORE){
            pass.motion=mv;pass.layout=m.finalLayout;
        }
    }
    Guard g(d.lock);d.passes[handle]=pass;
}
#define PASS(name,type) \
VkResult name(VkDevice h,const type *p,Alloc a,VkRenderPass *out){ \
    auto &d=device(h);auto r=d.name(h,p,a,out);if(r==VK_SUCCESS)rememberPass(d,p,*out);return r;}
PASS(CreateRenderPass,VkRenderPassCreateInfo)
PASS(CreateRenderPass2,VkRenderPassCreateInfo2)
PASS(CreateRenderPass2KHR,VkRenderPassCreateInfo2)
void DestroyRenderPass(VkDevice h,VkRenderPass v,Alloc a){
    auto &d=device(h);{Guard g(d.lock);d.passes.erase(v);}d.DestroyRenderPass(h,v,a);
}
VkResult CreateFramebuffer(VkDevice h,const VkFramebufferCreateInfo *p,Alloc a,VkFramebuffer *out){
    auto &d=device(h);auto r=d.CreateFramebuffer(h,p,a,out);
    if(r==VK_SUCCESS && d.app && !p->flags && p->layers==1 && p->attachmentCount && p->attachmentCount<=16){
        Guard g(d.lock);auto &a=d.frames[*out];a.n=p->attachmentCount;
        std::copy_n(p->pAttachments,a.n,a.v);
    }
    return r;
}
void DestroyFramebuffer(VkDevice h,VkFramebuffer v,Alloc a){
    auto &d=device(h);{Guard g(d.lock);d.frames.erase(v);}d.DestroyFramebuffer(h,v,a);
}
void beginPass(Device &d,VkCommandBuffer cb,const VkRenderPassBeginInfo *p){
    Guard g(d.lock);auto it=d.passes.find(p->renderPass);
    if(it==d.passes.end())return;
    auto &pass=it->second;
    Device::Views views{};
    auto fr=d.frames.find(p->framebuffer);
    if(!p->pNext && fr!=d.frames.end())views=fr->second;
    else if(p->pNext){
        const auto *imageless=static_cast<const VkRenderPassAttachmentBeginInfo*>(p->pNext);
        if(imageless->sType!=VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO || imageless->pNext ||
           !imageless->attachmentCount || imageless->attachmentCount>16)return;
        views.n=imageless->attachmentCount;
        std::copy_n(imageless->pAttachments,views.n,views.v);
    }else return;
    if(views.n<=std::max(pass.c,pass.z) || p->clearValueCount<=pass.z)return;
    consider(d,cb,p->renderArea,views.v[pass.c],views.v[pass.z],pass.cLayout,pass.zLayout,
             p->pClearValues[pass.z].depthStencil.depth);
    if(pass.motion<views.n)motion(d,cb,views.v[pass.motion],pass.layout);
}
void CmdBeginRenderPass(VkCommandBuffer cb,const VkRenderPassBeginInfo *p,VkSubpassContents c){
    auto &d=device(cb);beginPass(d,cb,p);d.CmdBeginRenderPass(cb,p,c);
}
void CmdEndRenderPass(VkCommandBuffer cb){
    auto &d=device(cb);d.CmdEndRenderPass(cb);d.finish(cb);
}
#define RP2(s) \
void CmdBeginRenderPass2##s(VkCommandBuffer cb,const VkRenderPassBeginInfo *p,const VkSubpassBeginInfo *info){ \
    auto &d=device(cb);beginPass(d,cb,p);d.CmdBeginRenderPass2##s(cb,p,info); } \
void CmdEndRenderPass2##s(VkCommandBuffer cb,const VkSubpassEndInfo *p){ \
    auto &d=device(cb);d.CmdEndRenderPass2##s(cb,p);d.finish(cb);}
RP2()
RP2(KHR)
template<class F,class Info>VkResult enqueue(F call,VkQueue q,uint32_t n,const Info *sub,VkFence done){
    auto &d=device(q);Slot *jobs[3];unsigned k=0;
    {Guard g(d.lock);
        auto add=[&](VkCommandBuffer cb){
            auto it=d.cmds.find(cb);
            if(it!=d.cmds.end() && it->second.recorded){
                auto *s=it->second.recorded;s->phase=Slot::Submitting;
                jobs[k++]=s;it->second.recorded=nullptr;
            }
        };
        for(unsigned i=0;i<n;i++){
            if constexpr(std::is_same_v<Info,VkSubmitInfo>){
                for(unsigned j=0;j<sub[i].commandBufferCount;j++)add(sub[i].pCommandBuffers[j]);
            }else{
                for(unsigned j=0;j<sub[i].commandBufferInfoCount;j++)add(sub[i].pCommandBufferInfos[j].commandBuffer);
            }
        }
    }
    auto r=call(q,n,sub,done);d.submit(q,jobs,k,r);return r;
}
#define SUB(name,type) \
VkResult name(VkQueue q,uint32_t n,const type *sub,VkFence done){return enqueue(device(q).name,q,n,sub,done);}
SUB(QueueSubmit,VkSubmitInfo)
SUB(QueueSubmit2,VkSubmitInfo2)
SUB(QueueSubmit2KHR,VkSubmitInfo2)
template<class T>T *link(const void *p,VkStructureType type){
    auto *c=(T*)p;
    while(c && (c->sType!=type||c->function!=VK_LAYER_LINK_INFO))c=(T*)c->pNext;
    return c;
}
VkResult CreateInstance(const VkInstanceCreateInfo *p,Alloc a,VkInstance *out){
    auto *c=link<VkLayerInstanceCreateInfo>(p->pNext,VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if(!c||!c->u.pLayerInfo)return VK_ERROR_INITIALIZATION_FAILED;
    auto gi=c->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    auto gp=c->u.pLayerInfo->pfnNextGetPhysicalDeviceProcAddr;
    c->u.pLayerInfo=c->u.pLayerInfo->pNext;
    auto fn=(PFN_vkCreateInstance)gi(nullptr,"vkCreateInstance");
    VkResult r=fn(p,a,out);
    if(r==VK_SUCCESS){
        auto destroy=(PFN_vkDestroyInstance)gi(*out,"vkDestroyInstance");
        Guard g(objects); instances[key(*out)]={*out,gi,gp,destroy};
    }
    return r;
}
void DestroyInstance(VkInstance h,Alloc a){
    auto close=instance(h).destroy;{Guard g(objects);instances.erase(key(h));}close(h,a);
}
VkResult CreateDevice(VkPhysicalDevice gpu,const VkDeviceCreateInfo *p,Alloc a,VkDevice *out){
    auto parent=instance(gpu);
    auto *c=link<VkLayerDeviceCreateInfo>(p->pNext,VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if(!c||!c->u.pLayerInfo)return VK_ERROR_INITIALIZATION_FAILED;
    auto gd=c->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    auto fn=(PFN_vkCreateDevice)c->u.pLayerInfo->pfnNextGetInstanceProcAddr(parent.handle,"vkCreateDevice");
    c->u.pLayerInfo=c->u.pLayerInfo->pNext;
    auto *d=new(std::nothrow) Device;
    if(!d)return VK_ERROR_OUT_OF_HOST_MEMORY;
    auto r=fn(gpu,p,a,out);if(r!=VK_SUCCESS){delete d;return r;}
    d->h=*out; d->next=gd;
#define LOAD(name) d->name=(PFN_vk##name)gd(*out,"vk"#name);
    API(LOAD)
    INTERNAL(LOAD)
#undef LOAD
    ((PFN_vkGetPhysicalDeviceMemoryProperties)parent.next(parent.handle,"vkGetPhysicalDeviceMemoryProperties"))(gpu,&d->mem);
    const char *game=getenv("SteamAppId"), *enabled=getenv("GFG_DIRECT");
    const char *scope=getenv("GFG_ECLIPSE_APP");
    if(game && enabled && !strcmp(enabled,"1") && (!scope || !strcmp(scope,game))){
        uint64_t id=0;
        for(;*game && id<UINT32_MAX && *game>='0' && *game<='9';++game)id=10*id+(*game-'0');
        if(!*game && id && id<UINT32_MAX && id!=769)d->app=uint32_t(id);
    }
    for(auto *node=static_cast<const VkBaseInStructure*>(p->pNext);node;node=node->pNext)
        if(node->sType==VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO &&
           reinterpret_cast<const VkDeviceGroupDeviceCreateInfo*>(node)->physicalDeviceCount>1)d->app=0;
    Guard g(objects);devices[key(*out)]=d;
    return r;
}
void DestroyDevice(VkDevice h,Alloc a){
    auto &d=device(h);
    {Guard g(d.lock);d.stop=true;d.cv.notify_one();}
    if(d.worker.joinable())d.worker.join();
    for(auto &s:d.slots)d.release(s);
    auto fn=d.DestroyDevice;{Guard g(objects);devices.erase(key(h));}
    delete &d;fn(h,a);
}
#define ENTRY(n) if(!strcmp(name,"vk"#n))return (PFN_vkVoidFunction)n;
PFN_vkVoidFunction intercept(const char *name){API(ENTRY)return nullptr;}
PFN_vkVoidFunction GetDeviceProcAddr(VkDevice h,const char *name){
    ENTRY(GetDeviceProcAddr)
    if(!h)return nullptr;
    auto fn=device(h).next(h,name);
    if(fn)if(auto p=intercept(name))return p;
    return fn;
}
PFN_vkVoidFunction GetInstanceProcAddr(VkInstance h,const char *name){
    ENTRY(GetInstanceProcAddr)
    ENTRY(GetDeviceProcAddr)
    ENTRY(CreateInstance)
    if(!h)return nullptr;
    ENTRY(CreateDevice)
    ENTRY(DestroyInstance)
    auto fn=instance(h).next(h,name);
    if(fn)if(auto p=intercept(name))return p;
    return fn;
}
PFN_vkVoidFunction getPhysical(VkInstance h,const char *name){
    if(!h)return nullptr;
    auto gp=instance(h).phys;
    return gp?gp(h,name):nullptr;
}
}
extern "C" __attribute__((visibility("default")))
VkResult vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v){
    if(!v || v->loaderLayerInterfaceVersion<2)return VK_ERROR_INITIALIZATION_FAILED;
    v->loaderLayerInterfaceVersion=2;
    v->pfnGetInstanceProcAddr=GetInstanceProcAddr;
    v->pfnGetDeviceProcAddr=GetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr=getPhysical;
    return VK_SUCCESS;
}
