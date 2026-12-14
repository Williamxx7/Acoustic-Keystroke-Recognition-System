#include "led.h"
#include <gpiod.h>
#include <stddef.h>
#include <stdio.h>

#define LED_GPIO 23

static struct gpiod_line_request *led;

void led_open(void)
{
    unsigned int pin = LED_GPIO;
    struct gpiod_chip *chip = gpiod_chip_open("/dev/gpiochip0");
    if (!chip) return;

    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *config = gpiod_line_config_new();
    gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_OUTPUT);
    gpiod_line_config_add_line_settings(config, &pin, 1, settings);
    led = gpiod_chip_request_lines(chip, NULL, config);
    if (!led) perror("Could not open the LED");

    gpiod_line_config_free(config);
    gpiod_line_settings_free(settings);
    gpiod_chip_close(chip);
}

void led_set(int on)
{
    if (led) gpiod_line_request_set_value(led, LED_GPIO, on);
}
