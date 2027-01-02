#ifndef VIVID_PLAYLIST_H
#define VIVID_PLAYLIST_H

#include "vivid_producer_config.h"

typedef struct _VividPlaylist VividPlaylist;

VividPlaylist* vivid_playlist_new(void);
void vivid_playlist_free(VividPlaylist* playlist);
void vivid_playlist_forget_display(VividPlaylist* playlist, const gchar* key);
void vivid_playlist_configure(VividPlaylist* playlist, const VividProducerConfig* config,
                              JsonObject* patch);
void vivid_playlist_refresh(VividPlaylist* playlist, const VividProducerConfig* config, gint64 now_usec);
gboolean vivid_playlist_matches(JsonObject* rule, const gchar* key, const gchar* clock, gboolean dark);
gboolean vivid_playlist_step(VividPlaylist* playlist, VividProducerConfig* config,
                             const gchar* key, gint64 now_usec, const gchar* clock, gboolean force);
JsonObject* vivid_playlist_status(const VividPlaylist* playlist, const VividProducerConfig* config,
                                  const GPtrArray* display_keys, const gchar* clock);
guint vivid_playlist_serial(const VividPlaylist* playlist);

#endif
