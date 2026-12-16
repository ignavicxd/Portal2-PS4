// DualShock 4 stick shaping (runtime/ps4/pad_shaping.c, task T037): axis
// conversion, radial dead zone without jumps, curves, turn acceleration, and
// stick-to-mouse camera movement that keeps slow aiming.
#include "checks.h"
#include "../runtime/ps4/pad_shaping.h"
#include <math.h>

static int near(float a, float b, float tolerance) { return fabsf(a - b) <= tolerance; }

RT_CHECK(ps4_pad_axes_and_dead_zone) {
    // Axis bytes: centre 0, both ends exactly +-1, monotonic.
    assert(pad_axis_from_u8(128) == 0.0f && pad_axis_from_u8(0) == -1.0f && pad_axis_from_u8(255) == 1.0f);
    for (int v = 1; v < 256; ++v) assert(pad_axis_from_u8((uint8_t)v) > pad_axis_from_u8((uint8_t)(v - 1)));
    assert(pad_axis_to_sdl(0) == 0 && pad_axis_to_sdl(1) == 32767 && pad_axis_to_sdl(-1) == -32768);
    assert(pad_axis_to_sdl(2) == 32767 && pad_axis_to_sdl(-2) == -32768 && pad_axis_to_sdl(NAN) == -32768);

    PadStickShape shape = pad_default_stick_shape();
    assert(near(shape.inner, 0.12f, 1e-6f) && near(shape.outer, 0.95f, 1e-6f) && shape.curve == PAD_CURVE_QUADRATIC);
    float x, y;
    // Inside the inner radius: nothing, also on diagonals (radial, not per axis).
    pad_shape_stick(&shape, 0.1f, 0.0f, &x, &y); assert(x == 0 && y == 0);
    pad_shape_stick(&shape, 0.08f, 0.08f, &x, &y); assert(x == 0 && y == 0);   // |v| = 0.113
    // A per-axis dead zone would kill the small y here; radial keeps the direction.
    pad_shape_stick(&shape, 0.6f, 0.05f, &x, &y); assert(x > 0 && y > 0 && near(y / x, 0.05f / 0.6f, 1e-4f));
    // Past the outer radius: full magnitude, direction kept.
    pad_shape_stick(&shape, 0.0f, -0.97f, &x, &y); assert(x == 0 && near(y, -1.0f, 1e-6f));
    pad_shape_stick(&shape, 0.7f, 0.7f, &x, &y); assert(near(sqrtf(x * x + y * y), 1.0f, 1e-5f));

    // No jumps: the output magnitude is continuous and non-decreasing along a sweep.
    float previous = 0;
    for (int i = 0; i <= 1000; ++i) {
        float m = (float)i / 1000.0f;
        pad_shape_stick(&shape, m * 0.6f, m * 0.8f, &x, &y);   // direction (0.6, 0.8), |v| = m
        float out = sqrtf(x * x + y * y);
        assert(out >= previous - 1e-6f && out - previous < 0.01f);
        previous = out;
    }

    // Curves at half travel between the radii.
    float half = (shape.inner + shape.outer) / 2;
    PadStickShape linear = shape; linear.curve = PAD_CURVE_LINEAR;
    PadStickShape cubic = shape; cubic.curve = PAD_CURVE_CUBIC;
    PadStickShape power = shape; power.curve = PAD_CURVE_EXPONENT; power.exponent = 1.5f;
    pad_shape_stick(&linear, half, 0, &x, &y); assert(near(x, 0.5f, 1e-5f));
    pad_shape_stick(&shape, half, 0, &x, &y); assert(near(x, 0.25f, 1e-5f));
    pad_shape_stick(&cubic, half, 0, &x, &y); assert(near(x, 0.125f, 1e-5f));
    pad_shape_stick(&power, half, 0, &x, &y); assert(near(x, powf(0.5f, 1.5f), 1e-5f));
    // Degenerate settings (outer <= inner) still give a sane full deflection.
    PadStickShape bad = {.inner = 0.5f, .outer = 0.4f, .curve = PAD_CURVE_LINEAR};
    pad_shape_stick(&bad, 1.0f, 0, &x, &y); assert(near(x, 1.0f, 1e-6f));
}

RT_CHECK(ps4_pad_turn_acceleration_and_look) {
    PadLookSettings look = pad_default_look_settings();
    assert(look.turn_accel == 1.0f && look.accel_delay_ms == 250 && near(look.speed_y, 0.8f, 1e-6f));
    PadLookState state = {0};

    // Acceleration: 1 until the delay, then up to 1 + turn_accel over the ramp; released resets.
    assert(pad_turn_multiplier(&look, &state, 1.0f, 200) == 1.0f);
    assert(pad_turn_multiplier(&look, &state, 1.0f, 50) == 1.0f);            // 250 ms: still the delay
    assert(near(pad_turn_multiplier(&look, &state, 1.0f, 200), 1.5f, 1e-5f)); // half the 400 ms ramp
    assert(near(pad_turn_multiplier(&look, &state, 1.0f, 1000), 2.0f, 1e-5f));
    assert(pad_turn_multiplier(&look, &state, 0.9f, 16) == 1.0f && state.held_ms == 0);
    PadLookSettings no_accel = look; no_accel.turn_accel = 0;
    assert(pad_turn_multiplier(&no_accel, &state, 1.0f, 5000) == 1.0f);

    // Look: one second at full deflection right is counts_per_second (before acceleration).
    PadLookSettings flat = look; flat.turn_accel = 0;
    state = (PadLookState){0};
    int dx, dy, total_x = 0, total_y = 0;
    for (int i = 0; i < 60; ++i) {   // 60 frames of 1000/60 ms: the carry keeps the fractions
        pad_look_delta(&flat, &state, 1.0f, 0.0f, (i % 3 == 2) ? 16 : 17, &dx, &dy);
        total_x += dx; total_y += dy;
    }
    assert(abs(total_x - 1500) <= 1 && total_y == 0);

    // Slow aiming: a tiny deflection that gives < 1 count per frame still moves over time.
    state = (PadLookState){0};
    total_x = 0;
    for (int i = 0; i < 60; ++i) { pad_look_delta(&flat, &state, 0.02f, 0.0f, 16, &dx, &dy); total_x += dx; }
    assert(total_x >= 27 && total_x <= 29);   // 0.02 * 1500 * 0.96 s = 28.8

    // Vertical: speed_y and invert_y.
    state = (PadLookState){0};
    pad_look_delta(&flat, &state, 0.0f, 1.0f, 100, &dx, &dy); assert(dx == 0 && dy == 120);   // 1500*0.1*0.8
    flat.invert_y = 1; state = (PadLookState){0};
    pad_look_delta(&flat, &state, 0.0f, 1.0f, 100, &dx, &dy); assert(dy == -120);

    // Released stick: no leftover drift from the carry.
    state = (PadLookState){.carry_x = 0.9f, .carry_y = -0.9f};
    pad_look_delta(&flat, &state, 0.0f, 0.0f, 16, &dx, &dy);
    assert(dx == 0 && dy == 0 && state.carry_x == 0 && state.carry_y == 0);

    // With acceleration, holding full right for 1.5 s moves faster than without.
    state = (PadLookState){0};
    int accelerated = 0;
    for (int i = 0; i < 90; ++i) { pad_look_delta(&look, &state, 1.0f, 0.0f, 16, &dx, &dy); accelerated += dx; }
    assert(accelerated > 1500 * 1.44f * 1.3f);
}
