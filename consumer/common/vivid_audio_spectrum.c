#include "vivid_audio_spectrum.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { WINDOW = 30, STEP = 10, BINS = VIVID_AUDIO_BANDS * STEP };
static const double pi = 3.14159265358979323846;
static const double weight_center = 0.5009999871;

typedef struct {
    double real, imag;
} Complex;

struct VividAudioSpectrum {
    int length;
    int fft_size;
    int frames;
    bool pending;
    float* pcm;
    Complex* chirp;
    Complex* kernel;
    Complex* phases;
    Complex* work;
    double weights[BINS];
    uint8_t bands[BINS];
};

static inline Complex
multiply(Complex a, Complex b)
{
    return (Complex){a.real * b.real - a.imag * b.imag,
                     a.real * b.imag + a.imag * b.real};
}

static void
transform(const VividAudioSpectrum* spectrum, Complex* data, bool inverse)
{
    const int size = spectrum->fft_size;
    for (int i = 1, j = 0; i < size; i++) {
        int bit = size >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            Complex tmp = data[i];
            data[i] = data[j];
            data[j] = tmp;
        }
    }

    for (int half = 1; half < size; half *= 2) {
        const Complex* phases = spectrum->phases + half;
        for (int offset = 0; offset < size; offset += half * 2) {
            for (int i = 0; i < half; i++) {
                Complex phase = phases[i];
                if (inverse)
                    phase.imag = -phase.imag;
                const Complex even = data[offset + i];
                const Complex odd = multiply(data[offset + i + half], phase);
                data[offset + i] = (Complex){even.real + odd.real, even.imag + odd.imag};
                data[offset + i + half] = (Complex){even.real - odd.real, even.imag - odd.imag};
            }
        }
    }
}

VividAudioSpectrum*
vivid_audio_spectrum_new(int sample_rate)
{
    if (sample_rate <= 0)
        return NULL;
    VividAudioSpectrum* spectrum = calloc(1, sizeof(*spectrum));
    if (!spectrum)
        return NULL;

    const int length = (int)(fmax(sample_rate / 44100.0, 1.0) * VIVID_AUDIO_BANDS * WINDOW);
    spectrum->length = length;
    spectrum->frames = (int)(length - (double)STEP / WINDOW * length);

    /* Bluestein's convolution only needs output bins [0, BINS). For these
     * bins k and input indices n, k - n ranges from 1 - length to BINS - 1.
     * Packing just those lags halves the FFT size at 48 kHz while preserving
     * the exact sample-rate-dependent DFT length and frequency spacing. */
    int size = 1;
    while (size < length + BINS - 1)
        size *= 2;
    spectrum->fft_size = size;
    spectrum->pcm = calloc(2 * spectrum->frames, sizeof(float));
    spectrum->chirp = calloc(length, sizeof(Complex));
    spectrum->kernel = calloc(size, sizeof(Complex));
    spectrum->phases = calloc(size, sizeof(Complex));
    spectrum->work = calloc(size, sizeof(Complex));
    if (!spectrum->pcm || !spectrum->chirp || !spectrum->kernel ||
        !spectrum->phases || !spectrum->work) {
        vivid_audio_spectrum_free(spectrum);
        return NULL;
    }

    for (int half = 1; half < size; half *= 2) {
        const double angle = -pi / half;
        const Complex step = {cos(angle), sin(angle)};
        Complex phase = {1, 0};
        for (int i = 0; i < half; i++) {
            spectrum->phases[half + i] = phase;
            phase = multiply(phase, step);
        }
    }
    for (int i = 0; i < length; i++) {
        const double angle = pi * ((int64_t)i * i % (2 * length)) / length;
        const Complex kernel = {cos(angle), sin(angle)};
        spectrum->chirp[i] = (Complex){kernel.real, -kernel.imag};
        if (i < BINS)
            spectrum->kernel[i] = kernel;
        if (i > 0)
            spectrum->kernel[size - i] = kernel;
    }
    transform(spectrum, spectrum->kernel, false);

    for (int i = 1; i < BINS; i++) {
        const double x = (double)(i - 1) / (BINS - 1);
        const int band = (int)(pow(x, 0.25) * VIVID_AUDIO_BANDS);
        const int next = spectrum->bands[i - 1] + 1;
        spectrum->bands[i] = band < next ? band : next;
        spectrum->weights[i] = weight_center - cos(pi * x) * (1 - weight_center);
    }
    return spectrum;
}

void
vivid_audio_spectrum_free(VividAudioSpectrum* spectrum)
{
    if (!spectrum)
        return;
    free(spectrum->pcm);
    free(spectrum->chirp);
    free(spectrum->kernel);
    free(spectrum->phases);
    free(spectrum->work);
    free(spectrum);
}

void
vivid_audio_spectrum_append(VividAudioSpectrum* spectrum, const void* pcm, size_t frames)
{
    if (!frames)
        return;

    /* Only the newest window is sampled. A typical 33 ms capture already
     * fills it, so copy its tail directly and retain a prefix only for short
     * fragments. The initial calloc supplies silence before the first window. */
    const size_t capacity = spectrum->frames;
    const size_t stride = 2 * sizeof(float);
    if (frames >= capacity) {
        memcpy(spectrum->pcm, (const uint8_t*)pcm + (frames - capacity) * stride, capacity * stride);
    } else {
        const size_t keep = capacity - frames;
        memmove(spectrum->pcm, spectrum->pcm + 2 * frames, keep * stride);
        memcpy(spectrum->pcm + 2 * keep, pcm, frames * stride);
    }
    spectrum->pending = true;
}

static void
analyze_channel(VividAudioSpectrum* spectrum, int channel, float* output)
{
    Complex* work = spectrum->work;
    const int size = spectrum->fft_size;

    /* The unpopulated tail represents zero PCM in the same biased complex
     * encoding as the live samples. Only the convolution padding is zero. */
    for (int i = 0; i < spectrum->length; i++) {
        const double sample = i < spectrum->frames ? spectrum->pcm[2 * i + channel] : 0;
        const double real = 127.0 * (sample + 1);
        work[i] = multiply((Complex){real, 1.0 / real}, spectrum->chirp[i]);
    }
    memset(work + spectrum->length, 0, (size - spectrum->length) * sizeof(*work));
    transform(spectrum, work, false);
    for (int i = 0; i < size; i++)
        work[i] = multiply(work[i], spectrum->kernel[i]);
    transform(spectrum, work, true);

    double peaks[VIVID_AUDIO_BANDS] = {0};
    for (int i = 1; i < BINS; i++) {
        const Complex bin = multiply(work[i], spectrum->chirp[i]);
        const double power = (bin.real * bin.real + bin.imag * bin.imag) * spectrum->weights[i];
        const int band = spectrum->bands[i];
        if (isfinite(power) && power > peaks[band])
            peaks[band] = power;
    }
    /* Normalize the inverse FFT and take the square root once per band. */
    const double scale = 0.001 * BINS / (spectrum->length * 0.5) / size;
    for (int band = 0; band < VIVID_AUDIO_BANDS; band++)
        output[band] = (float)(sqrt(peaks[band]) * scale);
}

bool
vivid_audio_spectrum_read(VividAudioSpectrum* spectrum, float samples[VIVID_AUDIO_SAMPLES])
{
    if (!spectrum->pending)
        return false;
    spectrum->pending = false;
    analyze_channel(spectrum, 0, samples);
    analyze_channel(spectrum, 1, samples + VIVID_AUDIO_BANDS);
    return true;
}
