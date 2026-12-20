// SPDX-License-Identifier: GPL-3.0-or-later
// Compile one compute pipeline only. No queue submission or GPU timing.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

#define CHECK(f) do { VkResult r = (f); if (r != VK_SUCCESS) { fprintf(stderr, "%s: %d\n", #f, r); return 1; } } while (0)
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f || fseek(f, 0, SEEK_END)) return 1;
    long size = ftell(f);
    if (size <= 0 || size % 4) return 1;
    rewind(f);
    uint32_t *code = malloc(size);
    if (!code || fread(code, 1, size, f) != (size_t)size) return 1;
    fclose(f);
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_2};
    VkInstanceCreateInfo ii = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ii, NULL, &instance));
    VkPhysicalDevice gpu;
    uint32_t count=1;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    if (count != 1) return 1;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    printf("%s\n", props.deviceName);
    float priority = 1.f;
    VkDeviceQueueCreateInfo qi = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&priority};
    VkPhysicalDeviceFeatures feat = {.shaderStorageImageWriteWithoutFormat=VK_TRUE};
    VkDeviceCreateInfo di = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&qi,.pEnabledFeatures=&feat};
    VkDevice device;
    CHECK(vkCreateDevice(gpu, &di, NULL, &device));
    VkDescriptorSetLayoutBinding bindings[] = {
        {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,NULL},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,NULL},
        {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,16,VK_SHADER_STAGE_COMPUTE_BIT,NULL}
    };
    VkDescriptorSetLayoutCreateInfo li = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=3,.pBindings=bindings};
    VkDescriptorSetLayout set;
    CHECK(vkCreateDescriptorSetLayout(device,&li,NULL,&set));
    VkPipelineLayoutCreateInfo pi = {.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,.pSetLayouts=&set};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(device,&pi,NULL,&layout));
    VkShaderModuleCreateInfo si = {.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=size,.pCode=code};
    VkShaderModule shader;
    CHECK(vkCreateShaderModule(device,&si,NULL,&shader));
    VkComputePipelineCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,.layout=layout,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=shader,.pName="main"}};
    uint32_t key=atoi(argv[2]);
    VkSpecializationMapEntry entry={0,0,sizeof(key)};
    VkSpecializationInfo spec={1,&entry,sizeof(key),&key};
    if(key)ci.stage.pSpecializationInfo=&spec;
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&ci,NULL,&pipeline));
    vkDestroyPipeline(device,pipeline,NULL);
    vkDestroyShaderModule(device,shader,NULL);
    vkDestroyPipelineLayout(device,layout,NULL);
    vkDestroyDescriptorSetLayout(device,set,NULL);
    vkDestroyDevice(device,NULL);
    vkDestroyInstance(instance,NULL);
    free(code);
    return 0;
}
