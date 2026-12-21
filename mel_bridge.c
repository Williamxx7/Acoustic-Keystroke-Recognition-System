#include "mel_bridge.h"
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MODEL_PATH "recordings/best_model.pt"

extern char **environ;

static int run_python(char *arguments[])
{
    pid_t process_id;
    int error = posix_spawnp(&process_id, arguments[0], NULL, NULL, arguments, environ);
    if (error != 0) {
        fprintf(stderr, "Could not start %s: %s\n", arguments[1], strerror(error));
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
    char *segment[] = { "python3", "melSpec/gemSpec.py", (char *)recording_wav_path, NULL };
    if (run_python(segment) != 0) return 1;

    if (access(MODEL_PATH, F_OK) != 0) {
        printf("No model found at %s. Skipping this step.\n", MODEL_PATH);
        return 0;
    }

    // remove "/audio.wav" from the path
    char folder[256];
    snprintf(folder, sizeof(folder), "%s", recording_wav_path);
    char *last_slash = strrchr(folder, '/');
    if (last_slash != NULL) {
        *last_slash = '\0';
    } else {
        snprintf(folder, sizeof(folder), ".");
    }

    char spectrograms[300];
    snprintf(spectrograms, sizeof(spectrograms), "%s/spektrogrammer", folder);

    char *predict[] = { "python3", "pytorch_cnn/process.py", spectrograms, MODEL_PATH, NULL };
    return run_python(predict);
}
