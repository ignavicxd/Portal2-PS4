// Controller feel on the PS4: see pad_filter.h.
#include "pad_filter.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>

static PadFilterSettings settings;
static int configured, installed;
static uint32_t last_tick;

// One entry per controller (SDL instance id), so two pads never share stick
// positions. raw: latest stick positions (-1..1) from the axis events: 0 LX,
// 1 LY, 2 RX, 3 RY.
#define PAD_MAX 4
typedef struct {
    int used;
    SDL_JoystickID which;
    float raw[4];
    PadLookState look;
} PadState;
static PadState pads[PAD_MAX];
// Controllers the game has open (rt_pad_filter_set_controllers). With one, the
// right stick is the camera as mouse motion; with more (split screen) the mouse
// belongs to a single split-screen player, so each pad's right stick goes to the
// game as its own (reshaped) axis instead.
static int controllers = 1;
static int mouse_camera(void) { return controllers <= 1; }

static PadState *pad_for(SDL_JoystickID which) {
    for (int i = 0; i < PAD_MAX; i++)
        if (pads[i].used && pads[i].which == which) return &pads[i];
    for (int i = 0; i < PAD_MAX; i++)
        if (!pads[i].used) {
            memset(&pads[i], 0, sizeof(pads[i]));
            pads[i].used = 1;
            pads[i].which = which;
            return &pads[i];
        }
    return &pads[(unsigned)which % PAD_MAX];   // more pads than slots: share one
}

PadFilterSettings pad_filter_default_settings(void) {
    PadFilterSettings s = {.move = pad_default_stick_shape(), .look_shape = pad_default_stick_shape(),
                           .look = pad_default_look_settings()};
    return s;
}

void rt_pad_filter_configure(const PadFilterSettings *s) {
    settings = *s;
    configured = 1;
}

static float from_sdl(int16_t value) { return value < 0 ? (float)value / 32768.0f : (float)value / 32767.0f; }

// SDL event filter: runs inside SDL_PushEvent, before the event watchers.
static int SDLCALL filter(void *userdata, SDL_Event *event) {
    (void)userdata;
    // PacBrew's PS4 SDL maps OPTIONS to BACK and the touchpad click to START (its
    // PS4_JoystickGetGamepadMapping: back = b4 = OPTIONS, start = b6 = TOUCH_PAD), so
    // OPTIONS did not open the pause menu. Swapped back: OPTIONS = START, touchpad =
    // BACK (the PS3's SELECT), matching the button glyphs.
    if (event->type == SDL_CONTROLLERBUTTONDOWN || event->type == SDL_CONTROLLERBUTTONUP) {
        if (event->cbutton.button == SDL_CONTROLLER_BUTTON_BACK) event->cbutton.button = SDL_CONTROLLER_BUTTON_START;
        else if (event->cbutton.button == SDL_CONTROLLER_BUTTON_START) event->cbutton.button = SDL_CONTROLLER_BUTTON_BACK;
        return 1;
    }
    if (event->type != SDL_CONTROLLERAXISMOTION) return 1;
    int axis = event->caxis.axis;
    if (axis != SDL_CONTROLLER_AXIS_LEFTX && axis != SDL_CONTROLLER_AXIS_LEFTY && axis != SDL_CONTROLLER_AXIS_RIGHTX &&
        axis != SDL_CONTROLLER_AXIS_RIGHTY)
        return 1;
    PadState *pad = pad_for(event->caxis.which);
    if (axis == SDL_CONTROLLER_AXIS_LEFTX || axis == SDL_CONTROLLER_AXIS_LEFTY) {
        int index = axis == SDL_CONTROLLER_AXIS_LEFTX ? 0 : 1;
        pad->raw[index] = from_sdl(event->caxis.value);
        float x, y;
        pad_shape_stick(&settings.move, pad->raw[0], pad->raw[1], &x, &y);
        event->caxis.value = pad_axis_to_sdl(index == 0 ? x : y);
    } else {
        int index = axis == SDL_CONTROLLER_AXIS_RIGHTX ? 2 : 3;
        pad->raw[index] = from_sdl(event->caxis.value);
        if (mouse_camera()) {
            event->caxis.value = 0;   // the camera moves through rt_pad_filter_tick
        } else {
            float x, y;
            pad_shape_stick(&settings.look_shape, pad->raw[2], pad->raw[3], &x, &y);
            event->caxis.value = pad_axis_to_sdl(index == 2 ? x : y);
        }
    }
    return 1;
}

void rt_pad_filter_tick(uint32_t now) {
    if (!configured) { settings = pad_filter_default_settings(); configured = 1; }
    if (!installed) {
        SDL_SetEventFilter(filter, NULL);
        installed = 1;
        last_tick = now;
        fprintf(stderr, "[pad] controller filter on: dead zone %.2f-%.2f, look speed %.2f/%.2f, turn accel %.2f\n",
                settings.move.inner, settings.move.outer, settings.look.speed_x, settings.look.speed_y,
                settings.look.turn_accel);
        return;
    }
    uint32_t dt = now - last_tick;
    if (!dt) return;
    last_tick = now;
    if (!mouse_camera()) return;
    if (dt > 100) dt = 100;   // after a stall, do not throw the camera around
    int dx = 0, dy = 0;
    for (int i = 0; i < PAD_MAX; i++) {
        if (!pads[i].used) continue;
        float sx, sy;
        pad_shape_stick(&settings.look_shape, pads[i].raw[2], pads[i].raw[3], &sx, &sy);
        int px, py;
        pad_look_delta(&settings.look, &pads[i].look, sx, sy, dt, &px, &py);
        dx += px; dy += py;
    }
    if (!dx && !dy) return;
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = SDL_MOUSEMOTION;
    SDL_Window *window = SDL_GetMouseFocus();
    e.motion.windowID = window ? SDL_GetWindowID(window) : 0;
    e.motion.xrel = dx;
    e.motion.yrel = dy;
    SDL_PushEvent(&e);
}

// Re-sends every known pad's right stick so the game sees it in the new mode:
// reshaped values when entering split screen, centred when back to the mouse camera.
static void resend_right_sticks(void) {
    if (!installed) return;
    for (int i = 0; i < PAD_MAX; i++) {
        if (!pads[i].used) continue;
        memset(&pads[i].look, 0, sizeof(pads[i].look));
        for (int axis = SDL_CONTROLLER_AXIS_RIGHTX; axis <= SDL_CONTROLLER_AXIS_RIGHTY; axis++) {
            SDL_Event e;
            memset(&e, 0, sizeof(e));
            e.type = SDL_CONTROLLERAXISMOTION;
            e.caxis.which = pads[i].which;
            e.caxis.axis = (Uint8)axis;
            e.caxis.value = pad_axis_to_sdl(pads[i].raw[axis == SDL_CONTROLLER_AXIS_RIGHTX ? 2 : 3]);
            SDL_PushEvent(&e);   // through filter(), which applies the new mode
        }
    }
}

void rt_pad_filter_set_controllers(int count) {
    if (count < 1) count = 1;
    if (count == controllers) return;
    int was_mouse = mouse_camera();
    controllers = count;
    if (was_mouse == mouse_camera()) return;
    fprintf(stderr, "[pad] %d controllers open: right stick %s\n", count,
            mouse_camera() ? "as mouse camera" : "as each pad's own axis (split screen)");
    resend_right_sticks();
}

void rt_pad_filter_reset(void) {
    if (installed) SDL_SetEventFilter(NULL, NULL);
    installed = configured = 0;
    controllers = 1;
    memset(pads, 0, sizeof(pads));
}
