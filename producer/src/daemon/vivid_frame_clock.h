#ifndef VIVID_FRAME_CLOCK_H
#define VIVID_FRAME_CLOCK_H

#include <glib.h>

gint64 vivid_frame_clock_next_deadline(gint64 start_usec, gint64 now_usec, guint fps);
guint vivid_frame_clock_start(guint fps, GSourceFunc callback, gpointer user_data);

#endif
