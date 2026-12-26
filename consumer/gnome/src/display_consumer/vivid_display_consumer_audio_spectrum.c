#include "vivid_display_consumer_audio_spectrum.h"
#include "vivid_audio_spectrum.h"

struct _VividDisplayConsumerAudioSpectrum {
    GObject parent_instance;
    VividAudioSpectrum* spectrum;
};

G_DEFINE_TYPE(VividDisplayConsumerAudioSpectrum, vivid_display_consumer_audio_spectrum, G_TYPE_OBJECT)

static void
vivid_display_consumer_audio_spectrum_finalize(GObject* object)
{
    VividDisplayConsumerAudioSpectrum* self = VIVID_DISPLAY_CONSUMER_AUDIO_SPECTRUM(object);
    vivid_audio_spectrum_free(self->spectrum);
    G_OBJECT_CLASS(vivid_display_consumer_audio_spectrum_parent_class)->finalize(object);
}

static void
vivid_display_consumer_audio_spectrum_class_init(VividDisplayConsumerAudioSpectrumClass* klass)
{
    G_OBJECT_CLASS(klass)->finalize = vivid_display_consumer_audio_spectrum_finalize;
}

static void
vivid_display_consumer_audio_spectrum_init(VividDisplayConsumerAudioSpectrum* self)
{
    (void)self;
}

VividDisplayConsumerAudioSpectrum*
vivid_display_consumer_audio_spectrum_new(gint sample_rate)
{
    VividAudioSpectrum* spectrum = vivid_audio_spectrum_new(sample_rate);
    if (!spectrum)
        return NULL;
    VividDisplayConsumerAudioSpectrum* self =
        g_object_new(VIVID_DISPLAY_CONSUMER_TYPE_AUDIO_SPECTRUM, NULL);
    self->spectrum = spectrum;
    return self;
}

/**
 * vivid_display_consumer_audio_spectrum_append:
 * @self: the spectrum analyzer
 * @pcm: (array length=length): interleaved stereo float32 samples
 * @length: number of bytes in the mapped audio buffer
 *
 * Copy the current window before the GStreamer buffer is unmapped.
 */
void
vivid_display_consumer_audio_spectrum_append(VividDisplayConsumerAudioSpectrum* self,
                                              const guint8* pcm,
                                              gsize length)
{
    vivid_audio_spectrum_append(self->spectrum, pcm, length / (2 * sizeof(float)));
}

/**
 * vivid_display_consumer_audio_spectrum_read:
 * @self: the spectrum analyzer
 *
 * Returns: (array fixed-size=128) (transfer full) (nullable): stereo bands, or
 *   %NULL when the previous read already consumed the latest samples
 */
gfloat*
vivid_display_consumer_audio_spectrum_read(VividDisplayConsumerAudioSpectrum* self)
{
    float samples[VIVID_AUDIO_SAMPLES];
    if (!vivid_audio_spectrum_read(self->spectrum, samples))
        return NULL;
    return g_memdup2(samples, sizeof(samples));
}
