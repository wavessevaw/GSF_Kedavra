// SPDX-License-Identifier: GPL-3.0-or-later
// Headless Vulkan application and receiver. Never call layer internals.
// A procedural sky and stationary slats are rasterized via attachment clears.
#include <vulkan/vulkan.h>
#include "../../gamescope/src/kfg/kfg_direct.hpp"
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <vector>
#include <algorithm>
using namespace EclipseDirect;
#define VK(x) do{auto r=(x);if(r!=VK_SUCCESS){fprintf(stderr,"%d %s %d\n",__LINE__,#x,r);abort();}}while(0)
constexpr int w=1280,h=800;
constexpr unsigned app=9876543;
VkDevice d;VkPhysicalDevice gpu; VkCommandBuffer cmd;
VkDeviceMemory allocate(VkMemoryRequirements r,VkMemoryPropertyFlags bits=0){
    VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(gpu,&m);
    unsigned i=0;
    while(i<m.memoryTypeCount && (!(r.memoryTypeBits&(1u<<i)) || (m.memoryTypes[i].propertyFlags&bits)!=bits))++i;
    assert(i<m.memoryTypeCount);
    VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,r.size,i};
    VkDeviceMemory out; VK(vkAllocateMemory(d,&a,nullptr,&out));return out;
}
struct Image {
    VkImage image;VkImageView view;VkDeviceMemory memory;
    void create(VkFormat fmt,bool z,bool transferable=true){
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType=VK_IMAGE_TYPE_2D;ci.format=fmt;ci.extent={w,h,1};ci.mipLevels=ci.arrayLayers=1;
        ci.samples=VK_SAMPLE_COUNT_1_BIT;
        ci.usage=(z?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
                 (transferable?VK_IMAGE_USAGE_TRANSFER_SRC_BIT:0);
        VK(vkCreateImage(d,&ci,nullptr,&image));
        VkMemoryRequirements r;vkGetImageMemoryRequirements(d,image,&r);
        memory=allocate(r);VK(vkBindImageMemory(d,image,memory,0));
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image=image;v.viewType=VK_IMAGE_VIEW_TYPE_2D;v.format=fmt;
        v.subresourceRange={z?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        if(fmt==VK_FORMAT_D24_UNORM_S8_UINT||fmt==VK_FORMAT_D32_SFLOAT_S8_UINT)v.subresourceRange.aspectMask|=VK_IMAGE_ASPECT_STENCIL_BIT;
        VK(vkCreateImageView(d,&v,nullptr,&view));
    }
    void destroy(){vkDestroyImageView(d,view,nullptr);vkDestroyImage(d,image,nullptr);vkFreeMemory(d,memory,nullptr);}
};
int main(int argc,char **argv){
    assert(argc==4);
    int mode=atoi(argv[1]);bool dynamic=mode!=0,reverse=mode==2,missing=mode==3;
    bool velocity=mode==4||mode==5;bool stencil=mode==6 || mode==7;
    int rate=atoi(argv[2]);
    Server server;
    server.update(app,w,h);
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};ai.apiVersion=VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ci.pApplicationInfo=&ai;
    VkInstance inst;VK(vkCreateInstance(&ci,nullptr,&inst));
    uint32_t count=1;VK(vkEnumeratePhysicalDevices(inst,&count,&gpu));
    float priority=1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,nullptr,0,0,1,&priority};
    VkPhysicalDeviceVulkan13Features f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f.dynamicRendering=f.synchronization2=VK_TRUE;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,&f,0,1,&qci};
    VK(vkCreateDevice(gpu,&dc,nullptr,&d));
    VkQueue q;vkGetDeviceQueue(d,0,0,&q);
    VkCommandPool pool;
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,0};
    VK(vkCreateCommandPool(d,&pc,nullptr,&pool));
    VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    VK(vkAllocateCommandBuffers(d,&cb,&cmd));
    VkFormat zfmt=mode==6?VK_FORMAT_D24_UNORM_S8_UINT:mode==7?VK_FORMAT_D32_SFLOAT_S8_UINT:reverse?VK_FORMAT_D16_UNORM:VK_FORMAT_D32_SFLOAT;
    Image rgb,z;rgb.create(VK_FORMAT_R8G8B8A8_UNORM,false);z.create(zfmt,true,!missing);
    Image mv;if(velocity)mv.create(VK_FORMAT_R16G16_SFLOAT,false);
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=w*h*4;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer read; VK(vkCreateBuffer(d,&bi,nullptr,&read));
    VkMemoryRequirements mr;vkGetBufferMemoryRequirements(d,read,&mr);
    auto mem=allocate(mr,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    VK(vkBindBufferMemory(d,read,mem,0));
    void *rgba=nullptr;VK(vkMapMemory(d,mem,0,VK_WHOLE_SIZE,0,&rgba));
    VkRenderPass rp{}; VkFramebuffer fb{};
    if(!dynamic){
        VkAttachmentDescription a[2]{};
        for(int i=0;i<2;i++){
            a[i].format=i?zfmt:VK_FORMAT_R8G8B8A8_UNORM;a[i].samples=VK_SAMPLE_COUNT_1_BIT;
            a[i].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a[i].storeOp=VK_ATTACHMENT_STORE_OP_STORE;
            a[i].finalLayout=VK_IMAGE_LAYOUT_GENERAL;
        }
        VkAttachmentReference c{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},zz{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};sub.colorAttachmentCount=1;sub.pColorAttachments=&c;sub.pDepthStencilAttachment=&zz;
        VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,nullptr,0,2,a,1,&sub};
        VK(vkCreateRenderPass(d,&ri,nullptr,&rp));
        VkImageView views[2]={rgb.view,z.view};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,nullptr,0,rp,2,views,w,h,1};
        VK(vkCreateFramebuffer(d,&fi,nullptr,&fb));
    }
    auto file=fopen(argv[3],"wb");assert(file);
    auto render=[&](int t,bool single){
        VK(vkResetCommandBuffer(cmd,0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if(single)begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd,&begin));
        VkClearValue vals[3]{};vals[1].depthStencil.depth=reverse?0:1;
        if(dynamic){
            VkRenderingAttachmentInfo at[3]{};
            for(int i=0;i<(velocity?3:2);++i){
                VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                m.image=i==2?mv.image:i?z.image:rgb.image;m.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;m.newLayout=VK_IMAGE_LAYOUT_GENERAL;
                m.srcQueueFamilyIndex=m.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                m.subresourceRange={i==1?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                if(i==1 && stencil)m.subresourceRange.aspectMask|=VK_IMAGE_ASPECT_STENCIL_BIT;
                m.dstAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&m);
                at[i].sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                at[i].imageView=i==2?mv.view:i?z.view:rgb.view;at[i].imageLayout=VK_IMAGE_LAYOUT_GENERAL;
                at[i].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;at[i].storeOp=VK_ATTACHMENT_STORE_OP_STORE;
                at[i].clearValue=vals[i];
            }
            VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
            info.renderArea.extent={w,h};info.layerCount=1;info.colorAttachmentCount=1;
            if(velocity)std::swap(at[1],at[2]);
            info.colorAttachmentCount=velocity?2:1;
            info.pColorAttachments=at;info.pDepthAttachment=at+info.colorAttachmentCount;
            if(stencil)info.pStencilAttachment=info.pDepthAttachment;
            vkCmdBeginRendering(cmd,&info);
        }else{
            VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,nullptr,rp,fb,{{0,0},{w,h}},2,vals};
            vkCmdBeginRenderPass(cmd,&info,VK_SUBPASS_CONTENTS_INLINE);
        }
        auto rectangle=[&](int x,int y,int width,int height,int r,int g,int b,bool near){
            VkClearRect rect{{{x,y},{unsigned(width),unsigned(height)}},0,1};
            VkClearAttachment a[2]{};
            a[0].aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
            a[0].clearValue.color={{r/255.f,g/255.f,b/255.f,1.f}};
            a[1].aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
            a[1].clearValue.depthStencil.depth=reverse?.75f:.25f;
            vkCmdClearAttachments(cmd,near?2:1,a,1,&rect);
            if(velocity){
                double xx=(x+width*.5-w*.5)/800.,step=3*rate*3.14159265359/(180.*90.);
                float dx=800.*(std::tan(std::atan(xx)+step)-xx);
                a[0].colorAttachment=1;
                a[0].clearValue.color={{near || t<3?0.f:mode==5?.74f:dx/w,0,0,0}};
                vkCmdClearAttachments(cmd,1,a,1,&rect);
            }
        };
        // Non-periodic wall. Exact perspective yaw per frame.
        int last=0;
        for(int k=-56;k<=56;k++){
            double angle=.022*k-rate*t*3.14159265359/(180.*90.);
            if(angle<-.74)continue;
            int x=std::min(w,std::max(0,int(640+800*std::tan(angle))));
            if(x>last){
                for(int y=0;y<20;y++){
                    unsigned n=unsigned((k+56)*199+y*317)*23237809u;
                    rectangle(last,y*40,x-last,40,65+n%174,60+(n>>11)%189,40+(n>>23)%204,false);
                }
                last=x;
            }
            if(last==w)break;
        }
        for(int i=0;i<5;i++)rectangle(80+243*i,75+21*i,27+7*i,570,35,27,13,true);
        if(dynamic)vkCmdEndRendering(cmd);else vkCmdEndRenderPass(cmd);
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&m,0,nullptr,0,nullptr);
        VkBufferImageCopy copy{};copy.imageExtent={w,h,1};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        vkCmdCopyImageToBuffer(cmd,rgb.image,VK_IMAGE_LAYOUT_GENERAL,read,1,&copy);
        m.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;m.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&m,0,nullptr,0,nullptr);
        VK(vkEndCommandBuffer(cmd));
        if(dynamic){
            VkCommandBufferSubmitInfo cmdInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,nullptr,cmd,1};
            VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};submit.commandBufferInfoCount=1;submit.pCommandBufferInfos=&cmdInfo;
            VK(vkQueueSubmit2(q,1,&submit,VK_NULL_HANDLE));
        }else{
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;
            VK(vkQueueSubmit(q,1,&submit,VK_NULL_HANDLE));
        }
        VK(vkQueueWaitIdle(q)); // test harness only
    };
    render(0,true);
    server.update(app,w,h);
    fprintf(stderr,"handshake mode %d online %d\n",mode,server.online());
    assert(server.online()!=(missing||mode==8));
    if(missing||mode==8){render(1,true);server.update(app,w,h);assert(!server.packets);}
    else{
        render(1,false);server.update(app,w,h);assert(!server.packets);
        for(int t=0;t<=6;t++){
            render(t,true);
            for(unsigned n=0;n<200 && server.packets<=unsigned(t);n++){server.update(app,w,h);usleep(250);}
            assert(server.packets==unsigned(t+1));
            std::vector<uint8_t> v(W*H*Count*5);
            assert(server.motion()==velocity);
            server.copy(v.data(),1,velocity);
            unsigned fg=0;
            for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){
                int at=4*((2*y+1)*h/(2*H)*w+(2*x+1)*w/(2*W));
                auto c=(uint8_t*)rgba+at;auto a=&v[4*(y*W+x)];
                assert(a[2]==(54*c[0]+183*c[1]+19*c[2]+128)/256);
                assert((a[0]>200)==(c[0]==35));fg+=a[0]>200;
            }
            assert(fg>1500);
            fwrite(rgba,1,w*h*4,file);
            fwrite(v.data(),1,W*H*4,file);
            if(velocity)fwrite(v.data()+W*H*4*Count,1,W*H,file);
        }
        assert(server.available(w,h)>0 && !server.available(w-1,h));
        usleep(140000);assert(!server.available(w,h));
        server.update(0,0,0);assert(!server.online());
        render(0,true);
    }
    fclose(file);
    if(fb)vkDestroyFramebuffer(d,fb,nullptr);
    if(rp)vkDestroyRenderPass(d,rp,nullptr);
    vkUnmapMemory(d,mem);vkDestroyBuffer(d,read,nullptr);vkFreeMemory(d,mem,nullptr);
    if(velocity)mv.destroy();
    rgb.destroy();z.destroy();vkDestroyCommandPool(d,pool,nullptr);
    vkDestroyDevice(d,nullptr);vkDestroyInstance(inst,nullptr);
    printf("PASS mode=%d, packets=%lu invalid=%lu\n",mode,server.packets,server.invalid);
}
