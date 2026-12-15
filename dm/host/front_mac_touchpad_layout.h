#ifndef FRONT_MAC_TOUCHPAD_LAYOUT_H
#define FRONT_MAC_TOUCHPAD_LAYOUT_H
#include "dm_input.h"
#include <math.h>

// AppKit points, measured from the bottom of the view like the game's sticks.
enum { TP_GEAR, TP_LEFT, TP_RIGHT, TP_FIRST_BUTTON, TP_COUNT = TP_FIRST_BUTTON + 16 };
typedef struct {
    double x, y, radius;
    uint64_t button;
    const char *label;
} touchpad_control;

static inline void touchpad_layout(double width, double height, int swapAB, int swapXY, int floating, touchpad_control controls[TP_COUNT]) {
    double u = fmin(1.6, fmin(width / 800, height / 450));
    double center = width / 2, top = height - 38 * u;
    controls[TP_GEAR] = (touchpad_control){center, top, 21 * u, 0, ""};
    controls[TP_LEFT] = (touchpad_control){84 * u, 88 * u, 52 * u, 0, "L"};
    controls[TP_RIGHT] = (touchpad_control){width - 212 * u, 84 * u, 48 * u, 0, "R"};
    // Reclaim the fixed stick gap only in floating mode. Leave the outer edge free for movement.
    const double dpad = (floating ? 145 : 211) * u, dy = 83 * u, face = width - 89 * u, fy = 92 * u;
    // Touch bypasses the physical controller mapper. Move each label and its
    // guest button together so drawing and hit testing use the same layout.
    double a = swapAB ? 0 : 34*u, b = swapAB ? 34*u : 0;
    double x = swapXY ? 34*u : 0, y = swapXY ? 0 : 34*u;
    touchpad_control buttons[] = {
        {dpad - 25*u, dy, 17*u, DM_BTN_LEFT, "\xe2\x86\x90"}, {dpad, dy + 25*u, 17*u, DM_BTN_UP, "\xe2\x86\x91"},
        {dpad + 25*u, dy, 17*u, DM_BTN_RIGHT, "\xe2\x86\x92"}, {dpad, dy - 25*u, 17*u, DM_BTN_DOWN, "\xe2\x86\x93"},
        {face + a, fy - b, 21*u, DM_BTN_A, "A"}, {face + b, fy - a, 21*u, DM_BTN_B, "B"},
        {face - x, fy + y, 21*u, DM_BTN_X, "X"}, {face - y, fy + x, 21*u, DM_BTN_Y, "Y"},
        {42*u, top, 19*u, DM_BTN_ZL, "ZL"}, {91*u, top, 19*u, DM_BTN_L, "L"},
        {width - 42*u, top, 19*u, DM_BTN_ZR, "ZR"}, {width - 91*u, top, 19*u, DM_BTN_R, "R"},
        {center - 52*u, top, 17*u, DM_BTN_MINUS, "\xe2\x88\x92"}, {center + 52*u, top, 17*u, DM_BTN_PLUS, "+"},
        {146*u, top, 17*u, DM_BTN_LS, "L3"}, {width - 146*u, top, 17*u, DM_BTN_RS, "R3"},
    };
    for (int i = TP_FIRST_BUTTON; i < TP_COUNT; i++) controls[i] = buttons[i - TP_FIRST_BUTTON];
}

static inline int touchpad_hit(const touchpad_control controls[TP_COUNT], double x, double y, int enabled) {
    // The hidden left stick's nominal circle can overlap a direction. Test buttons first.
    for (int i = (enabled ? TP_COUNT : 1) - 1; i >= 0; i--) {
        touchpad_control c = controls[i];
        if (c.radius > 0 && hypot(x - c.x, y - c.y) <= c.radius) return i;
    }
    return -1;
}

static inline void touchpad_stick(touchpad_control c, double x, double y, int32_t axes[2]) {
    double dx = x - c.x, dy = y - c.y, distance = hypot(dx, dy);
    double limit = fmax(c.radius, distance);
    if (limit <= 0 || distance <= c.radius * .08) { axes[0] = axes[1] = 0; return; }
    axes[0] = (int32_t)lround(DM_STICK_MAX * dx / limit);
    axes[1] = (int32_t)lround(DM_STICK_MAX * dy / limit);
}
#endif
