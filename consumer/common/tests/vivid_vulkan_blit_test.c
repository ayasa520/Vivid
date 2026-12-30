/* SPDX-License-Identifier: GPL-2.0-only */
#include "vivid_vulkan_blit.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <sys/eventfd.h>
#include <unistd.h>

/* Record just the Vulkan dispatch used by a texture switch. The test needs
 * actual descriptor lifetimes, but no GPU, window or Vulkan loader. */
typedef struct {
    VkResult submit_result;
    VkImageMemoryBarrier barriers[2];
    uint32_t count;
    unsigned submissions, releases;
} Trace;

static VkResult
reset_pool(VkDevice device, VkCommandPool pool, VkCommandPoolResetFlags flags)
{
    return VK_SUCCESS;
}

static VkResult
begin_command(VkCommandBuffer cb, const VkCommandBufferBeginInfo* info)
{
    return VK_SUCCESS;
}

static VkResult
end_command(VkCommandBuffer cb)
{
    return VK_SUCCESS;
}

static VkResult
busy(VkDevice device, VkFence fence)
{
    return VK_NOT_READY;
}

static void
barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst,
        VkDependencyFlags flags, uint32_t n_memory, const VkMemoryBarrier* memory,
        uint32_t n_buffers, const VkBufferMemoryBarrier* buffers,
        uint32_t n_images, const VkImageMemoryBarrier* images)
{
    Trace* trace = (Trace*)cb;
    g_assert_true(src & VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    g_assert_true(dst & VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    g_assert_cmpuint(n_images, <=, G_N_ELEMENTS(trace->barriers));
    trace->count = n_images;
    for (uint32_t i = 0; i < n_images; ++i)
        trace->barriers[i] = images[i];
}

static VkResult
submit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence)
{
    Trace* trace = (Trace*)queue;
    g_assert_cmpuint(count, ==, 1);
    g_assert_cmpuint(submits->commandBufferCount, ==, 1);
    g_assert_cmpuint(submits->signalSemaphoreCount, ==,
                     trace->barriers[0].dstQueueFamilyIndex == VK_QUEUE_FAMILY_FOREIGN_EXT);
    trace->submissions++;
    return trace->submit_result;
}

static VkResult
export_completion(VkDevice device, const VkSemaphoreGetFdInfoKHR* info, int* fd)
{
    g_assert_cmpint(info->handleType, ==, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT);
    *fd = eventfd(1, EFD_CLOEXEC);
    g_assert_cmpint(*fd, >=, 0);
    return VK_SUCCESS;
}

static int
release(int token, int fence, void* data)
{
    Trace* trace = data;
    g_assert_cmpint(fcntl(token, F_GETFD), >=, 0);
    g_assert_cmpint(fcntl(fence, F_GETFD), >=, 0);
    trace->releases++;
    return 0;
}

static void
test_switch(void)
{
    Trace trace = {0};
    ww_vk_blitter_t b = {
        .initialized = true, .queue = (VkQueue)&trace,
        .backend = {.queue_family_index = 4, .vkGetSemaphoreFdKHR = export_completion},
        .vkGetFenceStatus = busy, .vkResetCommandPool = reset_pool,
        .vkBeginCommandBuffer = begin_command, .vkCmdPipelineBarrier = barrier,
        .vkEndCommandBuffer = end_command, .vkQueueSubmit = submit,
    };
    for (size_t i = 0; i < G_N_ELEMENTS(b.ring); i++) {
        b.ring[i].cb = (VkCommandBuffer)&trace;
        b.ring[i].export_sem = (VkSemaphore)(uintptr_t)(i + 1);
        b.ring[i].completion_fd = -1;
    }

    VkImage a = (VkImage)(uintptr_t)1, c = (VkImage)(uintptr_t)2;
    int token = -1;
    g_assert_cmpint(ww_vk_blitter_switch_sample(&b, VK_NULL_HANDLE, a, -1, &token,
                                               release, &trace), ==, WW_VK_BLIT_SUBMITTED);
    g_assert_cmpuint(trace.releases, ==, 0);
    g_assert_cmpuint(trace.count, ==, 1);
    g_assert_true(trace.barriers[0].image == a);
    g_assert_cmpuint(trace.barriers[0].srcQueueFamilyIndex, ==, VK_QUEUE_FAMILY_FOREIGN_EXT);
    g_assert_cmpuint(trace.barriers[0].dstQueueFamilyIndex, ==, b.backend.queue_family_index);
    g_assert_cmpint(trace.barriers[0].newLayout, ==, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    /* A full ring consumes only the incoming acquire. If submission then
     * fails, the old token must still be usable on a successful retry. */
    const int held = eventfd(0, EFD_CLOEXEC);
    token = held;
    const int acquire = eventfd(0, EFD_CLOEXEC);
    g_assert_cmpint(held, >=, 0);
    g_assert_cmpint(acquire, >=, 0);
    b.ring[b.next_slot].armed = true;
    g_test_expect_message("VividDisplayConsumer", G_LOG_LEVEL_WARNING, "*dropped frame*");
    g_assert_cmpint(ww_vk_blitter_switch_sample(&b, a, c, acquire, &token, release, &trace),
                    ==, WW_VK_BLIT_DROPPED);
    g_test_assert_expected_messages();
    g_assert_cmpint(fcntl(acquire, F_GETFD), ==, -1);
    g_assert_cmpuint(trace.submissions, ==, 1);
    b.ring[b.next_slot].armed = false;
    trace.submit_result = VK_ERROR_DEVICE_LOST;
    g_test_expect_message("VividDisplayConsumer", G_LOG_LEVEL_CRITICAL, "*vkQueueSubmit failed*");
    g_assert_cmpint(ww_vk_blitter_switch_sample(&b, a, c, -1, &token, release, &trace), ==, -EIO);
    g_test_assert_expected_messages();
    g_assert_cmpint(token, ==, held);
    g_assert_cmpint(fcntl(held, F_GETFD), >=, 0);
    g_assert_cmpuint(trace.releases, ==, 0);

    trace.submit_result = VK_SUCCESS;
    g_assert_cmpint(ww_vk_blitter_switch_sample(&b, a, c, -1, &token, release, &trace),
                    ==, WW_VK_BLIT_SUBMITTED);
    g_assert_cmpint(token, ==, -1);
    g_assert_cmpint(fcntl(held, F_GETFD), ==, -1);
    g_assert_cmpuint(trace.releases, ==, 1);
    g_assert_cmpuint(trace.count, ==, 2);
    g_assert_true(trace.barriers[0].image == a);
    g_assert_true(trace.barriers[1].image == c);
    g_assert_cmpuint(trace.barriers[0].dstQueueFamilyIndex, ==, VK_QUEUE_FAMILY_FOREIGN_EXT);
    g_assert_cmpint(trace.barriers[0].newLayout, ==, VK_IMAGE_LAYOUT_GENERAL);
    g_assert_cmpuint(trace.barriers[1].dstQueueFamilyIndex, ==, b.backend.queue_family_index);

    token = eventfd(0, EFD_CLOEXEC);
    g_assert_cmpint(ww_vk_blitter_switch_sample(&b, c, VK_NULL_HANDLE, -1, &token, release, &trace),
                    ==, WW_VK_BLIT_SUBMITTED);
    g_assert_cmpuint(trace.count, ==, 1);
    g_assert_true(trace.barriers[0].image == c);
    g_assert_cmpint(token, ==, -1);
    g_assert_cmpuint(trace.releases, ==, 2);
}

int
main(int argc, char** argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/vulkan/switch/ownership", test_switch);
    return g_test_run();
}
