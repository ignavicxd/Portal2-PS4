// Controller filter (runtime/ps4/pad_filter.c) with real SDL events on the
// host: the left stick reaches the game's event watch already reshaped, the
// right stick arrives centred and becomes relative mouse motion, other axes
// pass unchanged.
#include "checks.h"
#include "../runtime/ps4/pad_filter.h"
#include <SDL2/SDL.h>

static int watched_axis = -1, watched_value;
static int SDLCALL watch(void *userdata, SDL_Event *event) {
    (void)userdata;
    if (event->type == SDL_CONTROLLERAXISMOTION) { watched_axis = event->caxis.axis; watched_value = event->caxis.value; }
    return 1;
}

static void push_axis(int axis, int16_t value) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = SDL_CONTROLLERAXISMOTION;
    e.caxis.axis = (Uint8)axis;
    e.caxis.value = value;
    assert(SDL_PushEvent(&e) == 1);
}
static int pop(SDL_Event *e, Uint32 type) { return SDL_PeepEvents(e, 1, SDL_GETEVENT, type, type) == 1; }

RT_CHECK(ps4_pad_filter_reshapes_sdl_events) {
    assert(!SDL_InitSubSystem(SDL_INIT_EVENTS));
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    SDL_AddEventWatch(watch, NULL);
    PadFilterSettings s = pad_filter_default_settings();
    s.look.turn_accel = 0;
    rt_pad_filter_configure(&s);
    rt_pad_filter_tick(1000);   // installs the filter
    SDL_Event e;

    // Left stick inside the dead zone: 0 for the watch and the queue.
    push_axis(SDL_CONTROLLER_AXIS_LEFTX, 3000);   // 0.09
    assert(watched_axis == SDL_CONTROLLER_AXIS_LEFTX && watched_value == 0);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 0);
    // Full left: full value, both places.
    push_axis(SDL_CONTROLLER_AXIS_LEFTX, -32768);
    assert(watched_value == -32768 && pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == -32768);
    // Half way (between the radii): the quadratic curve gives a quarter.
    push_axis(SDL_CONTROLLER_AXIS_LEFTX, (int16_t)(32767 * (0.12f + 0.95f) / 2));
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && abs(e.caxis.value - 32767 / 4) < 40);
    push_axis(SDL_CONTROLLER_AXIS_LEFTX, 0);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 0);

    // Right stick: centred for the game, camera through mouse motion on tick.
    push_axis(SDL_CONTROLLER_AXIS_RIGHTX, 32767);
    assert(watched_axis == SDL_CONTROLLER_AXIS_RIGHTX && watched_value == 0);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 0);
    rt_pad_filter_tick(1100);   // 100 ms full right: 1500 * 0.1 = 150 counts
    assert(pop(&e, SDL_MOUSEMOTION) && e.motion.xrel == 150 && e.motion.yrel == 0);
    rt_pad_filter_tick(1100);   // no time passed: nothing
    assert(!pop(&e, SDL_MOUSEMOTION));
    rt_pad_filter_tick(1600);   // a 500 ms stall is capped at 100 ms
    assert(pop(&e, SDL_MOUSEMOTION) && e.motion.xrel == 150);
    push_axis(SDL_CONTROLLER_AXIS_RIGHTX, 0);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION));
    rt_pad_filter_tick(1700);
    assert(!pop(&e, SDL_MOUSEMOTION));   // released: no drift

    // Triggers and buttons pass unchanged.
    push_axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT, 12345);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 12345);
    memset(&e, 0, sizeof(e));
    e.type = SDL_CONTROLLERBUTTONDOWN; e.cbutton.button = SDL_CONTROLLER_BUTTON_A; e.cbutton.state = SDL_PRESSED;
    assert(SDL_PushEvent(&e) == 1);
    assert(pop(&e, SDL_CONTROLLERBUTTONDOWN) && e.cbutton.button == SDL_CONTROLLER_BUTTON_A);

    rt_pad_filter_reset();
    push_axis(SDL_CONTROLLER_AXIS_LEFTX, 3000);   // filter removed: raw value again
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 3000);
    SDL_DelEventWatch(watch, NULL);
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
}

static void push_pad_axis(SDL_JoystickID which, int axis, int16_t value) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = SDL_CONTROLLERAXISMOTION;
    e.caxis.which = which;
    e.caxis.axis = (Uint8)axis;
    e.caxis.value = value;
    assert(SDL_PushEvent(&e) == 1);
}

// Split screen: each pad keeps its own sticks, and with two controllers open the
// right stick reaches the game as that pad's axis (the mouse would go to a single
// split-screen player).
RT_CHECK(ps4_pad_filter_split_screen_right_stick_per_pad) {
    assert(!SDL_InitSubSystem(SDL_INIT_EVENTS));
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    PadFilterSettings s = pad_filter_default_settings();
    s.look.turn_accel = 0;
    rt_pad_filter_configure(&s);
    rt_pad_filter_tick(1000);
    SDL_Event e;

    // One controller: mouse camera as before.
    push_pad_axis(0, SDL_CONTROLLER_AXIS_RIGHTX, 32767);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 0);
    rt_pad_filter_tick(1100);
    assert(pop(&e, SDL_MOUSEMOTION) && e.motion.xrel == 150);

    // Second controller opened: the held right stick is re-sent as an axis.
    rt_pad_filter_set_controllers(2);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.which == 0 && e.caxis.axis == SDL_CONTROLLER_AXIS_RIGHTX &&
           e.caxis.value == 32767);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.axis == SDL_CONTROLLER_AXIS_RIGHTY && e.caxis.value == 0);
    rt_pad_filter_tick(1200);
    assert(!pop(&e, SDL_MOUSEMOTION));   // no mouse camera in split screen
    push_pad_axis(1, SDL_CONTROLLER_AXIS_RIGHTY, -32768);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.which == 1 && e.caxis.value == -32768);
    push_pad_axis(1, SDL_CONTROLLER_AXIS_RIGHTY, 3000);   // dead zone applies
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 0);

    // Left sticks are independent: pad 0 full right, pad 1 full down; a shared
    // state would see (1, 1) and scale both down.
    push_pad_axis(0, SDL_CONTROLLER_AXIS_LEFTX, 32767);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.value == 32767);
    push_pad_axis(1, SDL_CONTROLLER_AXIS_LEFTY, 32767);
    assert(pop(&e, SDL_CONTROLLERAXISMOTION) && e.caxis.which == 1 && e.caxis.value == 32767);

    // Back to one controller: right sticks centred for the game, mouse again.
    rt_pad_filter_set_controllers(1);
    int resent = 0;
    while (pop(&e, SDL_CONTROLLERAXISMOTION)) { assert(e.caxis.value == 0); resent++; }
    assert(resent == 4);
    rt_pad_filter_tick(1300);
    assert(pop(&e, SDL_MOUSEMOTION) && e.motion.xrel == 150);   // pad 0 still held right

    rt_pad_filter_reset();
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
}
