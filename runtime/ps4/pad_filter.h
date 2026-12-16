// Controller feel on the PS4 (fork PS4, task T039): an SDL event filter that
// reshapes the DualShock 4 sticks before the game sees them, and camera
// movement from the right stick as relative mouse motion.
//
// The game reads its controller through events, in an SDL event watch of
// inputsystem.so as well as SDL_PollEvent (docs/controller-investigation-
// 2026-11-05.md); SDL2 calls the event filter inside SDL_PushEvent before the
// watchers and the queue, so both see the same reshaped values:
//   left stick   radial dead zone + response curve (pad_shaping.c)
//   right stick  sent to the game as centred; rt_pad_filter_tick() turns it
//                into SDL_MOUSEMOTION (curve, turn acceleration, carry)
//   other axes, buttons: unchanged
// Plain SDL: tests/checks_ps4_pad_filter.c runs it on the host.
#ifndef RT_PS4_PAD_FILTER_H
#define RT_PS4_PAD_FILTER_H
#include <stdint.h>
#include "pad_shaping.h"

typedef struct {
    PadStickShape move;       // left stick
    PadStickShape look_shape; // right stick, before pad_look_delta
    PadLookSettings look;
} PadFilterSettings;

PadFilterSettings pad_filter_default_settings(void);
// Settings in use from now on (task T048 loads them from settings.ini).
void rt_pad_filter_configure(const PadFilterSettings *settings);
// Once per guest event poll: installs the filter the first time, then sends
// the right stick's camera movement since the previous call (now: SDL ticks).
void rt_pad_filter_tick(uint32_t now);
// Number of controllers the game has open. 1 (or 0): right stick = mouse
// camera. 2 or more (split screen): the mouse goes to one split-screen player
// only, so each pad's right stick is passed as its own axis, reshaped like the
// left stick. Stick state is kept per controller (event `which`).
void rt_pad_filter_set_controllers(int count);
// Removes the filter and forgets the stick state (tests, shutdown).
void rt_pad_filter_reset(void);

#endif
