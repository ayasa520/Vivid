#pragma once

#include <glib-object.h>

G_BEGIN_DECLS

#define VIVID_DISPLAY_CONSUMER_TYPE_AUDIO_SPECTRUM (vivid_display_consumer_audio_spectrum_get_type())

G_DECLARE_FINAL_TYPE(VividDisplayConsumerAudioSpectrum,
                     vivid_display_consumer_audio_spectrum,
                     VIVID_DISPLAY_CONSUMER,
                     AUDIO_SPECTRUM,
                     GObject)

VividDisplayConsumerAudioSpectrum* vivid_display_consumer_audio_spectrum_new(gint sample_rate);
void vivid_display_consumer_audio_spectrum_append(VividDisplayConsumerAudioSpectrum* self,
                                                  const guint8* pcm,
                                                  gsize length);
gfloat* vivid_display_consumer_audio_spectrum_read(VividDisplayConsumerAudioSpectrum* self);

G_END_DECLS
