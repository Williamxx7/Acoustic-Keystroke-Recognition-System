#define _POSIX_C_SOURCE 200809L
#include "optag.h"
#include <alloca.h>
#include <stdbool.h>
#include <stdio.h>

#define MIC_DEVICE "plughw:0,0"
#define SAMPLE_RATE 48000

static int set_mic_format(snd_pcm_t *mic)
{
    snd_pcm_hw_params_t *params;
    snd_pcm_hw_params_alloca(&params);
    unsigned int rate = SAMPLE_RATE;
    int direction = 0;

    // The microphone sends 24-bit audio. We store each sample in 32 bits.
    if (snd_pcm_hw_params_any(mic, params) < 0) return -1;
    if (snd_pcm_hw_params_set_access(mic, params, SND_PCM_ACCESS_RW_INTERLEAVED) < 0) return -1;
    if (snd_pcm_hw_params_set_format(mic, params, SND_PCM_FORMAT_S32_LE) < 0) return -1;
    if (snd_pcm_hw_params_set_channels(mic, params, 1) < 0) return -1;
    if (snd_pcm_hw_params_set_rate_near(mic, params, &rate, &direction) < 0) return -1;
    if (rate != SAMPLE_RATE) return -1;

    return snd_pcm_hw_params(mic, params);
}

int configure_settings(struct audio_recorder *recorder)
{
    snd_pcm_t *mic;
    int error = snd_pcm_open(&mic, MIC_DEVICE, SND_PCM_STREAM_CAPTURE, 0);
    if (error < 0) {
        fprintf(stderr, "Could not open microphone %s (%s)\n", MIC_DEVICE, snd_strerror(error));
        return -1;
    }
    if (set_mic_format(mic) < 0) {
        fprintf(stderr, "Could not set the microphone to mono at %d Hz\n", SAMPLE_RATE);
        snd_pcm_close(mic);
        return -1;
    }

    recorder->pcm_handle = mic;
    return 0;
}

int configure_wavFile(struct audio_recorder *recorder, const char *path)
{
    SF_INFO format = {
        .samplerate = SAMPLE_RATE,
        .channels = 1,
        .format = SF_FORMAT_WAV | SF_FORMAT_PCM_32
    };

    recorder->wavFile = sf_open(path, SFM_WRITE, &format);
    if (!recorder->wavFile) {
        fprintf(stderr, "Could not create %s (%s)\n", path, sf_strerror(NULL));
        return -1;
    }
    return 0;
}

static int close_wav(struct audio_recorder *recorder)
{
    if (!recorder->wavFile) return 0;
    int error = sf_close(recorder->wavFile);
    recorder->wavFile = NULL;
    if (error != 0) {
        fprintf(stderr, "Could not close the WAV file\n");
        return -1;
    }
    return 0;
}

// Save the audio in the background until recording stops.
static void *record_loop(void *data)
{
    struct audio_recorder *recorder = data;
    snd_pcm_t *mic = recorder->pcm_handle;
    int32_t *samples = recorder->audio_buffer;
    bool has_audio = false;

    while (recorder->record_decider) {
        int ready = snd_pcm_wait(mic, 20);
        if (ready == 0) continue;
        if (ready < 0) {
            if (snd_pcm_recover(mic, ready, 0) < 0) return "The microphone is not responding";
            continue;
        }

        snd_pcm_sframes_t count = snd_pcm_readi(mic, samples, 1024);
        if (count < 0) {
            if (snd_pcm_recover(mic, (int)count, 0) < 0) return "Could not read audio from the microphone";
            continue;
        }
        if (count == 0) continue;

        if (sf_writef_int(recorder->wavFile, samples, count) != count)
            return "Could not save audio to the WAV file";
        has_audio = true;
    }

    if (!has_audio) return "The recording was empty";
    return NULL;
}

int start_recording(struct audio_recorder *recorder)
{
    if (recorder->thread_started || !recorder->pcm_handle || !recorder->wavFile) return -1;

    if (snd_pcm_prepare(recorder->pcm_handle) < 0 || snd_pcm_start(recorder->pcm_handle) < 0) {
        fprintf(stderr, "Could not start the microphone\n");
        close_wav(recorder);
        return -1;
    }

    recorder->record_decider = 1;
    if (pthread_create(&recorder->thread, NULL, record_loop, recorder) != 0) {
        fprintf(stderr, "Could not start recording\n");
        recorder->record_decider = 0;
        snd_pcm_drop(recorder->pcm_handle);
        close_wav(recorder);
        return -1;
    }
    recorder->thread_started = 1;
    return 0;
}

int stop_record(struct audio_recorder *recorder)
{
    if (!recorder->thread_started) return -1;

    // Finish saving the audio before closing the file.
    recorder->record_decider = 0;
    void *audio_error = NULL;
    pthread_join(recorder->thread, &audio_error);
    recorder->thread_started = 0;

    int mic_error = snd_pcm_drop(recorder->pcm_handle);
    int file_error = close_wav(recorder);
    if (audio_error) fprintf(stderr, "%s\n", (const char *)audio_error);
    if (mic_error < 0) fprintf(stderr, "Could not stop the microphone\n");
    if (audio_error || mic_error < 0 || file_error != 0) return -1;
    return 0;
}

int cleanup(struct audio_recorder *recorder)
{
    int result = recorder->thread_started ? stop_record(recorder) : close_wav(recorder);
    if (recorder->pcm_handle) {
        if (snd_pcm_close(recorder->pcm_handle) < 0) result = -1;
        recorder->pcm_handle = NULL;
    }
    return result;
}
