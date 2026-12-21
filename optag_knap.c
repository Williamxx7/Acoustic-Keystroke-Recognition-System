#define _POSIX_C_SOURCE 200809L
#include "optag.h"
#include "led.h"
#include "mel_bridge.h"
#include <gpiod.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

// Build with cc optag_knap.c optag_functions.c led.c mel_bridge.c -o optag_knap -lgpiod -lasound -lsndfile -pthread
#define BUTTON_GPIO 17

// The button reads 0 when pressed and 1 when released.
enum button_state { PRESSED = 0, RELEASED = 1 };

static struct gpiod_line_request *open_button(void);
static int wait_for_button(struct gpiod_line_request *button, enum button_state state);

// Each recording gets its own folder in predictions/.
// Not in recordings/, because train.py expects an info.jsonl there.
static void make_session_folder(char *wav_path, size_t size)
{
    char folder[64];
    snprintf(folder, sizeof(folder), "predictions/session_%lld", (long long)time(NULL));
    mkdir("predictions", 0755);
    mkdir(folder, 0755);
    snprintf(wav_path, size, "%s/audio.wav", folder);
}

static int record_once(struct gpiod_line_request *button, struct audio_recorder *recorder,
                       char *wav_path, size_t size)
{
    puts("Ready. Press and release the button to start recording.");
    if (wait_for_button(button, PRESSED) != 0) return -1;
    if (wait_for_button(button, RELEASED) != 0) return -1;

    make_session_folder(wav_path, size);
    if (configure_settings(recorder) != 0) return -1;
    if (configure_wavFile(recorder, wav_path) != 0) return -1;
    if (start_recording(recorder) != 0) return -1;
    led_set(1);

    puts("Recording. Press the button again to stop.");
    if (wait_for_button(button, PRESSED) != 0) return -1;
    led_set(0);
    return stop_record(recorder);
}

int main(void)
{
    struct audio_recorder recorder = {0};
    char wav_path[128];
    struct gpiod_line_request *button = open_button();
    if (!button) return 1;
    led_open();

    int result = record_once(button, &recorder, wav_path, sizeof(wav_path));
    gpiod_line_request_release(button);
    int close_result = cleanup(&recorder);
    if (result != 0 || close_result != 0) return 1;

    printf("Saved %s.\n", wav_path);
    return process_recording_with_python(wav_path);
}

static int wait_for_button(struct gpiod_line_request *button, enum button_state state)
{
    // Check the button every 10 ms. Wait for the same value five times in a row.
    const struct timespec delay = { .tv_nsec = 10000000L };
    int stable = 0;
    while (stable < 5) {
        nanosleep(&delay, NULL);
        int value = gpiod_line_request_get_value(button, BUTTON_GPIO);
        if (value < 0) {
            perror("Could not read the button");
            return -1;
        }
        if (value == (int)state) stable++;
        else stable = 0;
    }
    return 0;
}

static struct gpiod_line_request *open_button(void)
{
    const unsigned int pin = BUTTON_GPIO;
    struct gpiod_chip *chip = gpiod_chip_open("/dev/gpiochip0");
    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *config = gpiod_line_config_new();
    struct gpiod_line_request *button = NULL;

    if (!chip || !settings || !config) goto done;
    if (gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_INPUT) < 0) goto done;
    if (gpiod_line_settings_set_bias(settings, GPIOD_LINE_BIAS_PULL_UP) < 0) goto done;
    if (gpiod_line_config_add_line_settings(config, &pin, 1, settings) < 0) goto done;
    button = gpiod_chip_request_lines(chip, NULL, config);

done:
    if (!button) perror("Could not set up the button");
    if (config) gpiod_line_config_free(config);
    if (settings) gpiod_line_settings_free(settings);
    if (chip) gpiod_chip_close(chip);
    return button;
}
