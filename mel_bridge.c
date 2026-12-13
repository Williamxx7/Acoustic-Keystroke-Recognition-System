#include "mel_bridge.h"
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

// This is where train.py saves the model for the recordings folder.
#define MODEL_PATH "recordings/best_model.pt"

extern char **environ;

// Wait for the Python script to finish.
static int run_python(char *arguments[])
{
    pid_t process_id;
    int start_error = posix_spawnp(&process_id, arguments[0], NULL, NULL, arguments, environ);
    if (start_error != 0) {
        fprintf(stderr, "Could not start %s: %s\n", arguments[1], strerror(start_error));
        return 1;
    }

    int status;
    while (waitpid(process_id, &status, 0) == -1) {
        if (errno == EINTR) continue;
        perror("Could not wait for Python");
        return 1;
    }

    if (!WIFEXITED(status)) return 1;
    return WEXITSTATUS(status);
}

int process_recording_with_python(const char *recording_wav_path)
{
    // Save one mel spectrogram for each key press.
    char *segment[] = { "python3", "melSpec/gemSpec.py", (char *)recording_wav_path, NULL };
    if (run_python(segment) != 0) return 1;

    // Skip the next step if the model file is missing.
    if (access(MODEL_PATH, F_OK) != 0) {
        printf("No model found at %s. Skipping this step.\n", MODEL_PATH);
        return 0;
    }

    // gemSpec.py saves the spectrograms in a folder next to the WAV file.
    const char *last_slash = strrchr(recording_wav_path, '/');
    int folder_length = last_slash ? (int)(last_slash - recording_wav_path) : 1;
    const char *folder = last_slash ? recording_wav_path : ".";

    char spectrograms[256];
    snprintf(spectrograms, sizeof(spectrograms), "%.*s/spektrogrammer", folder_length, folder);

    // The model guesses which keys were pressed.
    char *predict[] = { "python3", "pytorch_cnn/process.py", spectrograms, MODEL_PATH, NULL };
    return run_python(predict);
}
