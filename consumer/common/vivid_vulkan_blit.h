/*
 * Protocol optimization changes in this file are derived from waywallen.
 * Source: local reference tree waywallen/ and upstream https://github.com/waywallen/waywallen.
 * Copyright owner for the waywallen-derived protocol optimization code:
 * https://github.com/hypengw <hypengwip@gmail.com>.
 */

/*
 * Vulkan DMA-BUF blitter shared by the GNOME and KDE consumers.
 *
 * Qt can sample compatible imported images on its graphics queue until the
 * next texture switch. Transfer-only imports use a local shadow image.
 * GTK's fallback imports a linear shadow export through GDK.
 *
 * Acquire is either complete or imported as a GPU wait. The completion
 * fence goes to the producer for slot reuse and to the shadow DMA-BUF
 * when exported. A small command ring allows copies to overlap without
 * stalling the UI or render thread. A full ring drops the incoming frame
 * without releasing the previous displayed slot.
 *
 * Reuses ww_vk_backend_t for the device-level fns it shares with the
 * dmabuf import path; resolves command-recording / fence / submit
 * fns separately.
 */

#ifndef WAYWALLEN_DISPLAY_BACKEND_VULKAN_BLIT_H
#define WAYWALLEN_DISPLAY_BACKEND_VULKAN_BLIT_H

#ifdef WW_HAVE_VULKAN

#    include "vivid_vulkan_backend.h"

#    include <vulkan/vulkan.h>

#    include <stdbool.h>
#    include <stdint.h>

#    ifdef __cplusplus
extern "C" {
#    endif

/* Number of copies that may be in flight on the GPU at once. The producer
 * exports a triple-buffered ring, so three pending copies cover the case
 * where every producer slot has been published but none has completed yet. */
#    define WW_VK_BLIT_RING_SIZE 3

/*
 * One in-flight copy. Each slot owns its command pool (vkResetCommandPool
 * must not touch a pool whose other buffers are still executing), the fence
 * that tells us when the slot may be recycled, and the two semaphores the
 * submission references. Semaphores referenced by a pending submission must
 * not be destroyed or re-imported until that submission has completed, so
 * they live for the whole blitter lifetime and are reused only after the
 * slot's fence has signaled.
 */
typedef struct ww_vk_blit_slot {
    VkCommandPool   pool;
    VkCommandBuffer cb;
    VkFence         fence;
    /* Owned until the slot retires. A successful VkFence SYNC_FD export
     * resets the fence, so waiting on the VkFence itself would never finish. */
    int completion_fd;
    /* True while a submission that signals `fence` may still be executing. */
    bool armed;

    /* Binary semaphore the acquire sync_file is imported into (temporary
     * payload). The queue wait consumes the payload, after which the next
     * import into the same semaphore is legal once `fence` has signaled. */
    VkSemaphore acquire_sem;

    /* Signal semaphore for the blit submission, exportable as SYNC_FD.
     * After submit, vkGetSemaphoreFdKHR(SYNC_FD) gives us a sync_file fd
     * for the still-pending copy. We ioctl-import it into the shadow
     * dmabuf's dma_resv as a DMA_BUF_SYNC_WRITE fence (GSK's later sample
     * submission then waits for the copy via kernel implicit DMA-BUF sync,
     * the pattern in gsk/gpu/gskgpudownloadop.c) and deliver it to the
     * producer's release gate. SYNC_FD export has copy transference, so the semaphore is
     * reset by the export and reusable for the slot's next submission. */
    VkSemaphore export_sem;
    /* Set when a submission signaled `export_sem` but the export failed, so
     * the semaphore stayed signaled. It is replaced once the slot is idle. */
    bool export_sem_stale;
} ww_vk_blit_slot_t;

typedef struct ww_vk_blitter {
    /* Embedded backend, loaded with install_debug_utils=false to avoid
     * doubling up driver log forwarding when the same VkInstance is
     * already bound via waywallen_display_bind_vulkan. */
    ww_vk_backend_t backend;
    VkQueue         queue;

    PFN_vkCreateCommandPool      vkCreateCommandPool;
    PFN_vkDestroyCommandPool     vkDestroyCommandPool;
    PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers;
    PFN_vkResetCommandPool       vkResetCommandPool;
    PFN_vkBeginCommandBuffer     vkBeginCommandBuffer;
    PFN_vkEndCommandBuffer       vkEndCommandBuffer;
    PFN_vkCmdPipelineBarrier     vkCmdPipelineBarrier;
    PFN_vkCmdCopyImage           vkCmdCopyImage;
    PFN_vkCreateFence            vkCreateFence;
    PFN_vkDestroyFence           vkDestroyFence;
    PFN_vkResetFences            vkResetFences;
    PFN_vkGetFenceStatus         vkGetFenceStatus;
    PFN_vkWaitForFences          vkWaitForFences;
    PFN_vkQueueSubmit            vkQueueSubmit;

    /* Resolved lazily on first ensure_shadow_exportable; NULL when the
     * relay path was never used. Required only for DMABUF_RELAY. */
    PFN_vkGetMemoryFdKHR            vkGetMemoryFdKHR;
    PFN_vkGetImageSubresourceLayout vkGetImageSubresourceLayout;

    ww_vk_blit_slot_t ring[WW_VK_BLIT_RING_SIZE];
    /* Index of the slot the next blit will use; always the oldest one. */
    unsigned next_slot;

    /* Diagnostics for the ring-full frame drop path; the counter is
     * reported in a rate-limited log line. */
    uint64_t dropped_frames;
    uint64_t dropped_frames_logged;

    /* Set once vkGetSemaphoreFdKHR(SYNC_FD) failed for a completed submit.
     * The blitter then falls back to a bounded CPU wait plus host-side
     * release signal for every frame, and logs the downgrade once. */
    bool sync_file_export_unavailable;

    VkImage        shadow_image;
    VkDeviceMemory shadow_mem;
    uint32_t       shadow_w;
    uint32_t       shadow_h;
    VkFormat       shadow_fmt;
    /* false until the first ww_vk_blitter_blit succeeds for this
     * shadow; reset to false on every shadow recreate. The host
     * checks this before exposing the shadow to Qt RHI as a sampled
     * texture — sampling a shadow whose layout is still UNDEFINED
     * (because no blit ran yet, e.g. textures_ready arrived but
     * frame_ready didn't) trips
     * VUID-vkCmdDraw-None-09600 and on NVIDIA ends in DEVICE_LOST. */
    bool shadow_has_content;

    /* Old shadows queued for delayed destruction. When the host's
     * size changes, the prior QSGVulkanTexture's VkImageView is
     * scheduled for destruction by Qt RHI's release queue but
     * doesn't actually go away until the *next* frame's
     * sync/render. Calling vkDestroyImage on the old shadow
     * inline trips VUID-vkDestroyImage-image-01000. We park the
     * old shadow handles here and the host calls
     * `ww_vk_blitter_tick_pending_destroys` once per frame; when
     * the per-entry countdown reaches zero (default 2 frames,
     * comfortably above Qt RHI's typical 1-frame deferred
     * release), we run vkDestroyImage / vkFreeMemory then. The
     * queue is small (4) — rapid simultaneous size changes beyond
     * that fall back to immediate destroy with a best-effort
     * vkDeviceWaitIdle, which is racy but unlikely. */
    struct {
        VkImage        image;
        VkDeviceMemory memory;
        int            frames_remaining;
    } pending_shadow_destroy[4];
    int pending_shadow_destroy_count;

    /* DMABUF_RELAY only: exported DMA-BUF fd + per-plane layout for the
     * current shadow image. `shadow_export_fd = -1` when the shadow was
     * created via the regular (non-exportable) path. Closed in
     * shutdown / replaced on every ensure_shadow_exportable call. */
    int      shadow_export_fd;
    uint32_t shadow_export_n_planes;
    uint32_t shadow_export_strides[4];
    uint64_t shadow_export_offsets[4];
    uint64_t shadow_export_modifier;

    bool initialized;
} ww_vk_blitter_t;

/*
 * Initialize. Returns 0 on success, negative errno on failure (struct
 * left zeroed). `host_get_proc` is the same callback shape backend_vulkan
 * uses; pass NULL to fall back to dlopen("libvulkan.so.1").
 */
int ww_vk_blitter_init(ww_vk_blitter_t* b, VkInstance instance, VkPhysicalDevice physical_device,
                       VkDevice device, uint32_t queue_family_index, VkQueue queue,
                       ww_vk_get_instance_proc_addr_fn host_get_proc);

/* Idempotent, safe to call on a zero-initialized struct. */
void ww_vk_blitter_shutdown(ww_vk_blitter_t* b);

/*
 * (Re-)create the shadow image when (w, h, fmt) differ from the
 * current one. No-op when they match. Returns 0 on success, negative
 * errno on failure.
 */
int ww_vk_blitter_ensure_shadow(ww_vk_blitter_t* b, uint32_t w, uint32_t h, VkFormat fmt);

/*
 * Allocate (or reallocate) a LINEAR-tiled, externally-exportable shadow
 * image. Used by WAYWALLEN_BACKEND_DMABUF_RELAY: the lib re-publishes
 * the shadow as a DMA-BUF for the host to import via its toolkit
 * (GdkDmabufTexture / wl_dmabuf).
 *
 * After success, the exported DMA-BUF fd + per-plane layout are stored
 * on the blitter and retrievable via `ww_vk_blitter_get_export`.
 *
 * Returns 0 on success, -EIO on any Vulkan failure, -ENOSYS when
 * vkGetMemoryFdKHR cannot be resolved on the device.
 */
int ww_vk_blitter_ensure_shadow_exportable(ww_vk_blitter_t* b, uint32_t w, uint32_t h,
                                           VkFormat fmt);

/*
 * Read back the exported DMA-BUF fd + per-plane layout of the current
 * shadow. The fd is lib-owned — callers MUST `dup(2)` if they want to
 * outlive the next `ensure_shadow_exportable`/shutdown call.
 *
 * `out_strides`/`out_offsets` must be arrays of length
 * WAYWALLEN_DMABUF_MAX_PLANES (4); only the first `*out_n_planes`
 * entries are written.
 *
 * Returns 0 on success, -EINVAL if no exportable shadow is currently
 * bound.
 */
int ww_vk_blitter_get_export(const ww_vk_blitter_t* b, int* out_fd, uint32_t* out_n_planes,
                             uint32_t out_strides[4], uint64_t out_offsets[4],
                             uint64_t* out_modifier);

/*
 * Return a source slot to the producer through the negotiated transport.
 * The callback borrows both descriptors. A real sync_file describes the
 * pending copy. -1 means no GPU work remains (including a skipped frame).
 * If attaching a pending fence fails, the blitter can retry with -1 only
 * after a successful bounded wait for actual GPU completion.
 */
typedef int (*ww_vk_blit_release_fn)(int token_fd, int sync_file_fd, void* user_data);

typedef enum ww_vk_blit_status {
    /* The copy was submitted; the shadow will hold this frame once it lands. */
    WW_VK_BLIT_SUBMITTED = 0,
    /* Every ring slot is still executing; the frame was skipped and its
     * source slot released. The shadow keeps the previous frame. */
    WW_VK_BLIT_DROPPED = 1,
} ww_vk_blit_status_t;

/*
 * Copy `imported` into the shadow. The producer releases imported
 * DMA-BUF images to VK_QUEUE_FAMILY_FOREIGN_EXT in GENERAL layout; the
 * blitter acquires that ownership, copies from TRANSFER_SRC_OPTIMAL, and
 * releases the image back to FOREIGN/GENERAL before completing.
 *
 * `acquire_sync_fd` is the producer's explicit acquire fence; ownership
 * transfers in (it is consumed by the semaphore import or closed). With
 * no GPU import support, dispatch after the FD becomes readable. The
 * blitter then checks the fence status without blocking. Pass -1 if the
 * frame is already known to be complete.
 *
 * `release_token_fd` ownership transfers in: the blitter routes it through
 * `release` (see above) and always closes it before returning. Pass -1
 * if the caller has no token to release.
 *
 * A bounded CPU wait is needed only if exporting or delivering the
 * completion fence fails. The caller must keep `imported` alive until
 * ww_vk_blitter_drain() has returned successfully or the blitter is shut
 * down, because the submission may still be executing when this returns.
 *
 * Returns WW_VK_BLIT_SUBMITTED or WW_VK_BLIT_DROPPED on success, negative
 * errno on failure.
 */
int ww_vk_blitter_blit(ww_vk_blitter_t* b, VkImage imported, uint32_t w, uint32_t h,
                       int acquire_sync_fd, int release_token_fd,
                       ww_vk_blit_release_fn release, void* release_user_data);

/*
 * Switch the native texture sampled by the scene graph, on its own graphics
 * queue. Pass VK_NULL_HANDLE for the first previous or the final next image.
 * The acquire descriptor is always consumed. The previous release token is
 * consumed and set to -1 only on submission. A drop or an error before
 * submission leaves the previous image with the caller, still safe to draw.
 * The caller retains the next token across all redraws until another switch.
 */
int ww_vk_blitter_switch_sample(ww_vk_blitter_t* b, VkImage previous, VkImage next,
                                int acquire_sync_fd, int* previous_token_fd,
                                ww_vk_blit_release_fn release, void* release_user_data);

/*
 * Wait until every in-flight copy has completed, bounded by `timeout_ns`.
 * Required before destroying an imported source image or replacing the
 * shadow. Returns 0 when the ring is idle, -ETIMEDOUT when a copy is still
 * executing after the timeout (the caller must then keep the referenced
 * resources alive), negative errno on other failures.
 */
int ww_vk_blitter_drain(ww_vk_blitter_t* b, uint64_t timeout_ns);

static inline VkImage ww_vk_blitter_shadow(const ww_vk_blitter_t* b) {
    return b ? b->shadow_image : VK_NULL_HANDLE;
}

static inline VkImageLayout ww_vk_blitter_shadow_layout(const ww_vk_blitter_t* b) {
    (void)b;
    return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

static inline bool ww_vk_blitter_initialized(const ww_vk_blitter_t* b) {
    return b && b->initialized;
}

/* True once at least one blit has populated the current shadow. The
 * host MUST gate any sampling of the shadow on this — see the comment
 * on `shadow_has_content` for the failure mode if it doesn't. */
static inline bool ww_vk_blitter_shadow_has_content(const ww_vk_blitter_t* b) {
    return b && b->shadow_has_content;
}

/* Process the deferred-destroy queue: decrement each entry's frame
 * countdown; for entries whose countdown reaches 0, run
 * vkDestroyImage + vkFreeMemory. Call this once per frame from the
 * host's render thread (typically at the top of updatePaintNode),
 * AFTER any Qt RHI frame boundary that would have processed its
 * own release queue — i.e. one frame after `ensure_shadow` queued
 * the old shadow. */
void ww_vk_blitter_tick_pending_destroys(ww_vk_blitter_t* b);

#    ifdef __cplusplus
} /* extern "C" */
#    endif

#endif /* WW_HAVE_VULKAN */
#endif /* WAYWALLEN_DISPLAY_BACKEND_VULKAN_BLIT_H */
