#pragma once
#include <stdint.h>

// Edit these three presets, then upload the st7789 firmware.
// Colour channels are {red, green, blue}, 0–255. Lower values are dimmer.
namespace TimerLeds {
struct Rgb { uint8_t red, green, blue; };
struct Chase { Rgb colour; uint32_t stepMs; };
struct Pulse { Rgb colour; uint32_t cycleMs; };

constexpr Chase Focus      = {{32, 10, 0}, 300};   // amber; ms per pixel
constexpr Pulse ShortBreak = {{32, 32, 0}, 3000};  // yellow; bright → dark → bright
constexpr Pulse LongBreak  = {{ 0, 32, 0}, 3000};  // green; ms per full pulse
constexpr uint32_t PausedToggleMs = 500; // all on, then all off, in the current phase colour

static_assert(Focus.stepMs > 0, "Focus LED step must be at least 1 ms");
static_assert(PausedToggleMs > 0, "Paused LED interval must be at least 1 ms");
static_assert(ShortBreak.cycleMs >= 2 && LongBreak.cycleMs >= 2,
              "Break LED cycles must be at least 2 ms");
}
