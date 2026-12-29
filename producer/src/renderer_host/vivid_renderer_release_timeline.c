#include "vivid_renderer_release_timeline.h"

#include <gio/gio.h>
#include <xf86drm.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

static gint
drm_error(gint result)
{
    if (result == 0)
        return 0;
    if (errno != 0)
        return errno;
    return result < 0 ? -result : result;
}

static gint64
wait_deadline_nsec(guint timeout_ms)
{
    return ((gint64)g_get_monotonic_time() * 1000) +
        ((gint64)timeout_ms * G_TIME_SPAN_MILLISECOND * 1000);
}

gboolean
vivid_renderer_release_timeline_init(VividRendererReleaseTimeline* timeline,
                                     gint drm_fd,
                                     GError** error)
{
    if (!timeline) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "release timeline storage is required");
        return FALSE;
    }
    memset(timeline, 0, sizeof(*timeline));
    timeline->drm_fd = drm_fd;
    timeline->event_fd = -1;
    g_mutex_init(&timeline->lock);

    /* The display and worker negotiate independently. A device may implement
     * binary syncobjs without the timeline ioctls needed for slot recycling.
     * Never substitute a pollable counter for a GPU fence on the display wire:
     * this counter only transports already completed, ordered release points. */
    guint64 supported = 0;
    errno = 0;
    gint result;
    if (drm_fd >= 0 && drmGetCap(drm_fd, DRM_CAP_SYNCOBJ_TIMELINE, &supported) == 0 && supported) {
        result = drmSyncobjCreate(drm_fd, 0, &timeline->handle);
    } else {
        timeline->event_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        result = timeline->event_fd < 0 ? -1 : 0;
        if (result == 0)
            g_message("VividRenderer: using eventfd release timeline");
    }
    if (result != 0) {
        const gint saved_error = drm_error(result);
        timeline->drm_fd = -1;
        g_mutex_clear(&timeline->lock);
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(saved_error),
                    "failed to create worker release timeline: %s",
                    g_strerror(saved_error));
        return FALSE;
    }
    timeline->mode = timeline->event_fd >= 0
        ? VIVID_RENDERER_SYNC_CAP_EVENTFD_TIMELINE : VIVID_RENDERER_SYNC_CAP_SYNCOBJ_TIMELINE;
    g_cond_init(&timeline->changed);
    return TRUE;
}

gboolean
vivid_renderer_release_timeline_take_export_fd(
    VividRendererReleaseTimeline* timeline,
    gint* out_fd,
    GError** error)
{
    if (!out_fd)
        return FALSE;
    *out_fd = -1;
    if (!timeline || !timeline->mode || timeline->export_taken) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "release timeline export is unavailable or was already taken");
        return FALSE;
    }

    if (timeline->event_fd >= 0) {
        *out_fd = fcntl(timeline->event_fd, F_DUPFD_CLOEXEC, 0);
        if (*out_fd < 0) {
            const gint saved_error = errno;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved_error),
                        "failed to duplicate release eventfd: %s", g_strerror(saved_error));
            return FALSE;
        }
        timeline->export_taken = TRUE;
        return TRUE;
    }

    errno = 0;
    const gint result = drmSyncobjHandleToFD(timeline->drm_fd,
                                             timeline->handle,
                                             out_fd);
    if (result != 0 || *out_fd < 0) {
        const gint saved_error = drm_error(result);
        if (*out_fd >= 0) {
            close(*out_fd);
            *out_fd = -1;
        }
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(saved_error),
                    "failed to export worker release timeline: %s",
                    g_strerror(saved_error));
        return FALSE;
    }
    const gint old_flags = fcntl(*out_fd, F_GETFD);
    if (old_flags < 0 || fcntl(*out_fd, F_SETFD, old_flags | FD_CLOEXEC) < 0) {
        const gint saved_error = errno;
        close(*out_fd);
        *out_fd = -1;
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(saved_error),
                    "failed to mark worker release timeline FD CLOEXEC: %s",
                    g_strerror(saved_error));
        return FALSE;
    }
    timeline->export_taken = TRUE;
    return TRUE;
}

guint64
vivid_renderer_release_timeline_allocate_point(
    VividRendererReleaseTimeline* timeline)
{
    if (!timeline || !timeline->mode)
        return 0;
    g_mutex_lock(&timeline->lock);
    if (timeline->next_point != G_MAXUINT64) {
        timeline->next_point++;
        const guint64 point = timeline->next_point;
        g_mutex_unlock(&timeline->lock);
        return point;
    }
    g_mutex_unlock(&timeline->lock);
    return 0;
}

/* eventfd coalesces writes, so the daemon writes the *delta* between two
 * contiguous completed points. Exactly one waiter may drain that counter.
 * Other waiters use the shared high-water mark and their own absolute
 * deadlines. Never hold the allocation mutex across a blocking syscall. */
static gint
wait_for_counter(VividRendererReleaseTimeline* timeline, guint64 point, guint timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() +
        (gint64)timeout_ms * G_TIME_SPAN_MILLISECOND;
    g_autoptr(GMutexLocker) guard = g_mutex_locker_new(&timeline->lock);
    while (timeline->completed < point) {
        if (timeline->polling) {
            if (!g_cond_wait_until(&timeline->changed, &timeline->lock, deadline))
                return ETIMEDOUT;
            continue;
        }
        eventfd_t delta;
        if (eventfd_read(timeline->event_fd, &delta) == 0) {
            if (delta > timeline->next_point - timeline->completed)
                return EPROTO;
            timeline->completed += delta;
            g_cond_broadcast(&timeline->changed);
            continue;
        }
        if (errno == EINTR)
            continue;
        if (errno != EAGAIN)
            return errno;

        const gint64 remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0)
            return ETIMEDOUT;
        timeline->polling = TRUE;
        g_mutex_unlock(&timeline->lock);
        struct pollfd pfd = { .fd = timeline->event_fd, .events = POLLIN };
        const gint result = poll(&pfd, 1, MIN(G_MAXINT, (remaining + 999) / 1000));
        const gint saved_error = errno;
        g_mutex_lock(&timeline->lock);
        timeline->polling = FALSE;
        g_cond_broadcast(&timeline->changed);
        if (result < 0 && saved_error != EINTR)
            return saved_error;
        if (result > 0 && !(pfd.revents & POLLIN))
            return EIO;
    }
    return 0;
}

gboolean
vivid_renderer_release_timeline_wait(VividRendererReleaseTimeline* timeline,
                                     guint64 release_point,
                                     guint timeout_ms,
                                     GError** error)
{
    if (release_point == 0)
        return TRUE;
    if (!timeline || !timeline->mode) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "release timeline is not initialized");
        return FALSE;
    }
    if (timeline->event_fd >= 0) {
        const gint status = wait_for_counter(timeline, release_point, timeout_ms);
        if (status == 0)
            return TRUE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(status),
                    "eventfd release point %" G_GUINT64_FORMAT " wait failed: %s",
                    release_point, g_strerror(status));
        return FALSE;
    }
    guint32 handle = timeline->handle;
    guint64 point = release_point;
    guint32 first_signaled = 0;
    errno = 0;
    const gint result = drmSyncobjTimelineWait(
        timeline->drm_fd,
        &handle,
        &point,
        1,
        wait_deadline_nsec(timeout_ms),
        DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL |
            DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
        &first_signaled);
    if (result == 0)
        return TRUE;
    const gint saved_error = drm_error(result);
    g_set_error(error,
                G_IO_ERROR,
                g_io_error_from_errno(saved_error),
                "worker release point %" G_GUINT64_FORMAT
                " did not complete within %u ms: %s",
                release_point,
                timeout_ms,
                g_strerror(saved_error));
    return FALSE;
}

gboolean
vivid_renderer_release_timeline_cancel(VividRendererReleaseTimeline* timeline,
                                       guint64 release_point,
                                       GError** error)
{
    if (!timeline || !timeline->mode || release_point == 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "cancellation requires an initialized non-zero release point");
        return FALSE;
    }

    /* Publication failed before the daemon could see this point. Both
     * backends require a contiguous sequence. Signaling a later DRM timeline
     * point would also retire every older frame, including in-flight reads.
     * Roll back only the last unpublished reservation and reuse its number. */
    g_autoptr(GMutexLocker) guard = g_mutex_locker_new(&timeline->lock);
    if (timeline->next_point != release_point || timeline->completed >= release_point) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "cannot cancel a published or superseded release point");
        return FALSE;
    }
    timeline->next_point--;
    return TRUE;
}

void
vivid_renderer_release_timeline_clear(VividRendererReleaseTimeline* timeline)
{
    if (!timeline || !timeline->mode)
        return;
    timeline->mode = 0;
    if (timeline->drm_fd >= 0 && timeline->handle != 0) {
        errno = 0;
        const gint result = drmSyncobjDestroy(timeline->drm_fd, timeline->handle);
        if (result != 0) {
            g_warning("VividRendererReleaseTimeline: destroy handle=%u failed: %s",
                      timeline->handle,
                      g_strerror(drm_error(result)));
        }
    }
    if (timeline->event_fd >= 0)
        close(timeline->event_fd);
    timeline->event_fd = -1;
    g_cond_clear(&timeline->changed);
    timeline->drm_fd = -1;
    timeline->handle = 0;
    timeline->next_point = 0;
    timeline->export_taken = FALSE;
    g_mutex_clear(&timeline->lock);
}
