/* Car's icon for the car's screen, and the test beep. */
#pragma once

#include <glib.h>

/* the VibeOS mark as a PNG, size x size */
GBytes *car_icon_png (int size);

/* a short tone: 16-bit PCM at rate and channels, freq Hz for ms milliseconds, with soft edges */
GBytes *car_tone (int rate, int channels, double freq, int ms);
