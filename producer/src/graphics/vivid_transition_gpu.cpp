/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_transition_gpu.h"
#include "vivid_vulkan_route.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <memory>

namespace
{
using namespace vivid::vulkan;

constexpr uint32_t shader[] = {
#include "vivid_transition_shader.inc"
};

struct Parameters
{
    uint32_t width, height;
    int32_t effect;
    float progress;
    VkBool32 swap_rb, old_premultiplied, new_premultiplied;
};

struct PixelBuffer
{
    VkBuffer buffer {};
    VkDeviceMemory memory {};
};

bool succeeded(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        g_warning("VividTransition: %s failed: %s", operation, vk_result_name(result));
    return result == VK_SUCCESS;
}

bool import_image(TransferRoute& route, const VividProducerBufferSet& pool,
                  const VividProducerBuffer& buffer, TransferImage& image)
{
    const auto format = fourcc_to_vk_format(pool.fourcc);
    VkExtent3D limit {};
    if (!buffer.n_planes || buffer.n_planes > VIVID_PRODUCER_MAX_PLANES ||
        format == VK_FORMAT_UNDEFINED ||
        !vivid_vulkan_dmabuf_import_limits(route.transfer.gpu, format, pool.modifier, &limit) ||
        pool.width > limit.width || pool.height > limit.height)
        return false;

    // Vivid exports dedicated images. Auxiliary planes describe the same
    // allocation and are addressed by their offsets in the first plane's FD.
    VkSubresourceLayout layouts[VIVID_PRODUCER_MAX_PLANES] {};
    for (uint32_t i = 0; i < buffer.n_planes; ++i) {
        layouts[i].offset = buffer.planes[i].offset;
        layouts[i].rowPitch = buffer.planes[i].stride;
    }
    const VividVulkanDmaBuf source {
        .format = format,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .width = pool.width,
        .height = pool.height,
        .modifier = pool.modifier,
        .fd = fcntl(buffer.planes[0].fd, F_DUPFD_CLOEXEC, 3),
        .size = buffer.size,
        .layouts = layouts,
        .plane_count = buffer.n_planes,
    };
    image.device = route.device;
    return succeeded(vivid_vulkan_import_dmabuf_take_fd(
        route.device, &route.importer, &source, &image.image, &image.memory), "import DMA-BUF");
}
} // namespace

struct _VividTransitionGpu
{
    TransferRoute route;
    TransferImage previous;
    std::array<TransferImage, VIVID_PRODUCER_MAX_BUFFERS> inputs;
    std::array<TransferImage, VIVID_PRODUCER_MAX_BUFFERS> outputs;
    std::array<PixelBuffer, 3> pixels {};
    VkDescriptorSetLayout set_layout {};
    VkDescriptorPool pool {};
    VkDescriptorSet set {};
    VkPipelineLayout layout {};
    VkPipeline pipeline {};
    VkFence fence {};
    Parameters params {};
    bool pending {};
    bool initialized {};

    ~_VividTransitionGpu()
    {
        const auto device = route.device;
        if (!device)
            return;
        // A switch or monitor removal can cancel a frame between submission
        // and the next poll. The worker must not reuse the input during a read.
        if (pending)
            vkDeviceWaitIdle(device);
        vkDestroyFence(device, fence, nullptr);
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyPipelineLayout(device, layout, nullptr);
        vkDestroyDescriptorPool(device, pool, nullptr);
        vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
        for (auto& pixel : pixels) {
            vkDestroyBuffer(device, pixel.buffer, nullptr);
            vkFreeMemory(device, pixel.memory, nullptr);
        }
    }

    bool create_buffers();
    bool create_pipeline();
    void copy_source(VkImage image, VkBuffer destination, const VkBufferImageCopy& region);
};

bool _VividTransitionGpu::create_buffers()
{
    const auto device = route.device;
    const VkDeviceSize size = VkDeviceSize(params.width) * params.height * 4;
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(route.transfer.gpu, &properties);
    if (!size || size > properties.limits.maxStorageBufferRange)
        return false;

    VkDescriptorSetLayoutBinding bindings[3] {};
    VkDescriptorBufferInfo buffers[3] {};
    for (uint32_t i = 0; i < pixels.size(); ++i) {
        auto& pixel = pixels[i];
        const VkBufferCreateInfo info {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = size,
            .usage = VkBufferUsageFlags(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) |
                (i == 2 ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        };
        if (!succeeded(vkCreateBuffer(device, &info, nullptr, &pixel.buffer), "create pixel buffer"))
            return false;
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, pixel.buffer, &requirements);
        const auto type = route.transfer.memory_type(requirements.memoryTypeBits,
                                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (!type)
            return false;
        const VkMemoryAllocateInfo allocation {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = requirements.size,
            .memoryTypeIndex = *type,
        };
        if (!succeeded(vkAllocateMemory(device, &allocation, nullptr, &pixel.memory), "allocate pixels") ||
            !succeeded(vkBindBufferMemory(device, pixel.buffer, pixel.memory, 0), "bind pixels"))
            return false;
        bindings[i] = { i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT };
        buffers[i] = { pixel.buffer, 0, size };
    }
    const VkDescriptorSetLayoutCreateInfo set_info {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3,
        .pBindings = bindings,
    };
    const VkDescriptorPoolSize count { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
    const VkDescriptorPoolCreateInfo pool_info {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = &count,
    };
    if (!succeeded(vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set_layout), "set layout") ||
        !succeeded(vkCreateDescriptorPool(device, &pool_info, nullptr, &pool), "descriptor pool"))
        return false;
    const VkDescriptorSetAllocateInfo alloc {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &set_layout,
    };
    if (!succeeded(vkAllocateDescriptorSets(device, &alloc, &set), "descriptor set"))
        return false;
    const VkWriteDescriptorSet write {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set,
        .descriptorCount = 3,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = buffers,
    };
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    return true;
}

bool _VividTransitionGpu::create_pipeline()
{
    const auto device = route.device;
    const VkPushConstantRange constants { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params) };
    const VkPipelineLayoutCreateInfo info {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &constants,
    };
    const VkFenceCreateInfo fence_info { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (!succeeded(vkCreatePipelineLayout(device, &info, nullptr, &layout), "pipeline layout") ||
        !succeeded(vkCreateFence(device, &fence_info, nullptr, &fence), "completion fence"))
        return false;
    VkShaderModule module;
    const VkShaderModuleCreateInfo shader_info {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(shader),
        .pCode = shader,
    };
    if (!succeeded(vkCreateShaderModule(device, &shader_info, nullptr, &module), "shader module"))
        return false;
    const VkComputePipelineCreateInfo compute {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = module,
            .pName = "main",
        },
        .layout = layout,
    };
    const VkResult status = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    return succeeded(status, "transition pipeline");
}

VividTransitionGpu* vivid_transition_gpu_new(const VividGpuDevice* device,
                                             const VividProducerBufferSet* previous,
                                             const VividProducerBufferSet* current,
                                             gboolean device_local,
                                             VividProducerBufferSet* output)
{
    if (previous->n_buffers != 1 || previous->width != current->width ||
        previous->height != current->height || !current->n_buffers ||
        current->n_buffers > VIVID_PRODUCER_MAX_BUFFERS)
        return nullptr;

    auto gpu = std::make_unique<VividTransitionGpu>();
    const ExportRequest request {
        .fourcc = current->fourcc,
        .modifier = current->modifier,
        .plane_count = current->buffers[0].n_planes,
        .require_modifier = true,
        .memory = device_local ? ExportMemory::DeviceLocal : ExportMemory::HostVisible,
    };
    auto& route = gpu->route;
    if (!route.ensure(*device, request))
        return nullptr;
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(route.transfer.gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> queues(count);
    vkGetPhysicalDeviceQueueFamilyProperties(route.transfer.gpu, &count, queues.data());
    if (!(queues[route.transfer.queue_family].queueFlags & VK_QUEUE_COMPUTE_BIT))
        return nullptr;

    gpu->params.width = current->width;
    gpu->params.height = current->height;
    gpu->params.swap_rb = current->fourcc != previous->fourcc;
    gpu->params.old_premultiplied = previous->premultiplied;
    gpu->params.new_premultiplied = current->premultiplied;
    if (!import_image(route, *previous, previous->buffers[0], gpu->previous) ||
        !gpu->create_buffers() || !gpu->create_pipeline())
        return nullptr;
    for (uint32_t i = 0; i < current->n_buffers; ++i) {
        const auto& input = current->buffers[i];
        if (input.index >= gpu->inputs.size() || gpu->inputs[input.index] ||
            !import_image(route, *current, input, gpu->inputs[input.index]))
            return nullptr;
    }

    *output = *current;
    output->n_buffers = gpu->outputs.size();
    for (uint32_t i = 0; i < output->n_buffers; ++i) {
        auto image = route.create_export_image(current->width, current->height, request);
        if (!image)
            return nullptr;
        auto& buffer = output->buffers[i];
        buffer.index = i;
        buffer.size = image->size;
        buffer.n_planes = image->n_planes;
        for (uint32_t p = 0; p < buffer.n_planes; ++p)
            buffer.planes[p] = { image->plane_fds[p], image->plane_strides[p], image->plane_offsets[p] };
        gpu->outputs[i] = std::move(*image);
    }
    return gpu.release();
}

void vivid_transition_gpu_free(VividTransitionGpu* gpu)
{
    delete gpu;
}

void _VividTransitionGpu::copy_source(VkImage image, VkBuffer destination, const VkBufferImageCopy& region)
{
    // The worker has released the image in GENERAL. Keep that layout while
    // reading it, including when the previous frame is still on the desktop.
    const auto cmd = route.command_buffer;
    VkImageMemoryBarrier barrier {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
        .dstQueueFamilyIndex = route.transfer.queue_family,
        .image = image,
        .subresourceRange = kColorRange,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL, destination, 1, &region);
    std::swap(barrier.srcQueueFamilyIndex, barrier.dstQueueFamilyIndex);
    std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
}

gboolean vivid_transition_gpu_submit(VividTransitionGpu* gpu, gint input, guint output,
                                     gint effect, gfloat progress)
{
    if (gpu->pending || output >= gpu->outputs.size() ||
        (input < 0 && !gpu->initialized) ||
        (input >= 0 && (guint(input) >= gpu->inputs.size() || !gpu->inputs[input])))
        return FALSE;

    auto& route = gpu->route;
    const auto cmd = route.command_buffer;
    auto& target = gpu->outputs[output];
    const ExportTransfer transfer { target.image, route.transfer.queue_family, target.initialized };
    const VkBufferImageCopy region {
        .imageSubresource = kColorLayer,
        .imageExtent = { gpu->params.width, gpu->params.height, 1 },
    };
    if (!succeeded(begin_transfer(cmd), "begin composition"))
        return FALSE;
    if (!gpu->initialized)
        gpu->copy_source(gpu->previous.image, gpu->pixels[0].buffer, region);
    if (input >= 0)
        gpu->copy_source(gpu->inputs[input].image, gpu->pixels[1].buffer, region);

    VkMemoryBarrier barrier {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
    gpu->params.effect = effect;
    gpu->params.progress = progress;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, gpu->pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, gpu->layout, 0, 1, &gpu->set, 0, nullptr);
    vkCmdPushConstants(cmd, gpu->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(gpu->params), &gpu->params);
    vkCmdDispatch(cmd, (gpu->params.width + 15) / 16, (gpu->params.height + 15) / 16, 1);

    const auto acquire = transfer.acquire();
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 1, &barrier, 0, nullptr, 1, &acquire);
    vkCmdCopyBufferToImage(cmd, gpu->pixels[2].buffer, target.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    const auto release = transfer.release();
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &release);
    const VkSubmitInfo submit {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    if (!succeeded(vkEndCommandBuffer(cmd), "end composition") ||
        !succeeded(vkResetFences(route.device, 1, &gpu->fence), "reset fence") ||
        !succeeded(vkQueueSubmit(route.graphics_queue, 1, &submit, gpu->fence), "submit composition"))
        return FALSE;
    target.initialized = true;
    gpu->pending = true;
    gpu->initialized = true;
    return TRUE;
}

gint vivid_transition_gpu_poll(VividTransitionGpu* gpu)
{
    if (!gpu->pending)
        return 1;
    const auto result = vkGetFenceStatus(gpu->route.device, gpu->fence);
    if (result == VK_NOT_READY)
        return 0;
    gpu->pending = false;
    return succeeded(result, "poll completion") ? 1 : -1;
}
