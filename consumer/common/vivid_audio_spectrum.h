#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { VIVID_AUDIO_BANDS = 64, VIVID_AUDIO_SAMPLES = 2 * VIVID_AUDIO_BANDS };

typedef struct VividAudioSpectrum VividAudioSpectrum;

VividAudioSpectrum* vivid_audio_spectrum_new(int sample_rate);
void vivid_audio_spectrum_free(VividAudioSpectrum* spectrum);

/* Append native float32 stereo frames on the same thread that reads the spectrum.
 * Each read consumes the latest window once, with the left bands followed by right. */
void vivid_audio_spectrum_append(VividAudioSpectrum* spectrum, const void* pcm, size_t frames);
bool vivid_audio_spectrum_read(VividAudioSpectrum* spectrum, float samples[VIVID_AUDIO_SAMPLES]);

#ifdef __cplusplus
}
#endif
