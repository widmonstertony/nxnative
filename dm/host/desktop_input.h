// Keyboard profiles publish Switch buttons separately from physical controllers. The Mac front end owns capture and events.
#pragma once
#include "dm_input.h"
#include "input_map.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DESKTOP_KEYS 131
#define DESKTOP_MOUSE_LEFT 128
#define DESKTOP_MOUSE_RIGHT 129
#define DESKTOP_MOUSE_MIDDLE 130
#define DESKTOP_RUN (1ull << 62)

typedef struct {
    int enabled, look, movement, touch;   // movement: 0 stick, 1 steering, 2 D-pad, 3 none
    unsigned char down[DESKTOP_KEYS];
    uint64_t binding[DESKTOP_KEYS];
    int8_t axis[DESKTOP_KEYS];   // NX2Apple function ids for the remappable stick directions
    double walk, sensitivity, gain, deadzone, dx, dy, rx, ry, quiet;
    int invert_y, plus_shift;
    uint64_t look_focus, look_modifier;
} desktop_input;

static const struct { const char *name; int code; } desktop_keys[] = {
    {"A",0},{"S",1},{"D",2},{"F",3},{"H",4},{"G",5},{"Z",6},{"X",7},{"C",8},{"V",9},
    {"Q",12},{"W",13},{"E",14},{"R",15},{"Y",16},{"T",17},{"1",18},{"2",19},{"3",20},{"4",21},
    {"6",22},{"5",23},{"9",25},{"7",26},{"8",28},{"0",29},{"O",31},{"U",32},{"I",34},{"P",35},
    {"+",24},{"-",27},{"Numpad+",69},{"Numpad-",78},{"Enter",36},{"L",37},{"J",38},{"K",40},{"N",45},{"M",46},{"Tab",48},{"Space",49},{"Escape",53},
    {"Shift",56},{"Alt",58},{"Ctrl",59},{"Right Shift",60},{"Right Option",61},{"Right Control",62},{"Left",123},{"Right",124},{"Down",125},{"Up",126},
    {"MouseLeft",DESKTOP_MOUSE_LEFT},{"MouseRight",DESKTOP_MOUSE_RIGHT},{"MouseMiddle",DESKTOP_MOUSE_MIDDLE}
};
static int desktop_key(const char *name) {
    for (size_t i = 0; i < sizeof desktop_keys / sizeof *desktop_keys; i++)
        if (!strcasecmp(name, desktop_keys[i].name)) return desktop_keys[i].code;
    return -1;
}
static int desktop_button(const char *name, uint64_t *button) {
    static const char *const names[] = {"A","B","X","Y","LS","RS","L","R","ZL","ZR","PLUS","MINUS","LEFT","UP","RIGHT","DOWN"};
    if (!strcmp(name,"RUN")) { *button = DESKTOP_RUN; return 1; }
    if (!strcmp(name,"TOUCH") || !strcmp(name,"NONE")) { *button = 0; return 1; }
    for (int i = 0; i < 16; i++) if (!strcmp(name,names[i])) { *button = 1ull << i; return 1; }
    return 0;
}
static void desktop_release(desktop_input *s) {
    memset(s->down,0,sizeof s->down);
    s->dx = s->dy = s->rx = s->ry = s->quiet = 0; s->plus_shift = 0;
}
static int desktop_remap(desktop_input *s, const char *spec);
// Validate a whole profile before enabling it. Unknown or malformed bindings keep the classic keyboard available.
static int desktop_load(desktop_input *s, const char *path) {
    memset(s,0,sizeof *s); s->walk = s->sensitivity = s->gain = 1; s->deadzone = 3600.0 / DM_STICK_MAX;
    memset(s->axis, -1, sizeof s->axis);
    FILE *f = path ? fopen(path,"r") : NULL;
    if (!f) return 0;
    desktop_input next = *s;
    static const int aliases[] = {38,40,32,34,3,5,12,14,6,8,36,48,123,126,124,125};
    for (int i = 0; i < 16; i++) next.binding[aliases[i]] = 1ull << i;
    char line[1024]; int valid = 1, bindings = 0;
    while (fgets(line,sizeof line,f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char *end = strpbrk(line,"\r\n"); if (end) *end = 0;
        char *value = strchr(line,'\t');
        if (!value) { valid = 0; break; }
        *value++ = 0;
        char *note = strchr(value,'\t'); if (note) *note = 0;
        if (!strcmp(line,"mouse_look")) {
            if (strcmp(value,"0") && strcmp(value,"1")) { valid = 0; break; }
            next.look = atoi(value);
        } else if (!strcmp(line,"movement")) {
            static const char *const modes[] = {"stick","steering","dpad","none"};
            int found = 0;
            for (int i = 0; i < 4; i++) if (!strcmp(value,modes[i])) { next.movement = i; found = 1; }
            if (!found) { valid = 0; break; }
        } else if (!strcmp(line,"mouse_focus_button") || !strcmp(line,"mouse_focus_modifier")) {
            uint64_t mask;
            if (!desktop_button(value,&mask) || !mask || mask >= (1ull << 16)) { valid = 0; break; }
            if (!strcmp(line,"mouse_focus_button")) next.look_focus = mask; else next.look_modifier = mask;
        } else if (!strcmp(line,"mouse_gain") || !strcmp(line,"mouse_deadzone")) {
            char *tail; double v = strtod(value,&tail);
            int gain = !strcmp(line,"mouse_gain");
            if (*tail || !isfinite(v) || (gain ? (v <= 0 || v > 8) : (v < 0 || v > 0.8))) { valid = 0; break; }
            if (gain) next.gain = v; else next.deadzone = v;
        } else if (!strcmp(line,"walk_scale")) {
            char *tail; double v = strtod(value,&tail);
            if (*tail || !isfinite(v) || v <= 0 || v > 1) { valid = 0; break; }
            next.walk = v;
        } else {
            int code = desktop_key(line); uint64_t mask;
            if (code < 0 || !desktop_button(value,&mask)) { valid = 0; break; }
            next.binding[code] = mask; bindings++;
            if (code == DESKTOP_MOUSE_LEFT) next.touch = !strcmp(value, "TOUCH");
        }
    }
    if (ferror(f)) valid = 0;
    fclose(f);
    if (!valid || !bindings) return -1;
    next.enabled = 1; *s = next;
    desktop_remap(s, NULL);
    return 1;
}
// NX2Apple's DM_KEYMAP protocol moves a function, including all aliases, to one physical key.
// Profiles remain the defaults; this override is kept in the game's launcher preferences.
static int desktop_remap_one(void *ctx, int function, const char *value, size_t length) {
    int8_t *map = ctx;
    int code = length == 4 && !strncasecmp(value, "none", length) ? -1 : im_key_code(value, length);
    if (code != -1 && !key_code_bindable((unsigned)code) && (code < DESKTOP_MOUSE_LEFT || code >= DESKTOP_KEYS)) return 0;
    for (int key = 0; key < DESKTOP_KEYS; key++) if (map[key] == function) map[key] = -1;
    if (code >= 0) map[code] = (int8_t)function;
    return 1;
}
static int desktop_remap(desktop_input *s, const char *spec) {
    int8_t map[DESKTOP_KEYS];
    memset(map, -1, sizeof map);
    for (int c = 0; c < DESKTOP_KEYS; c++) {
        uint64_t b = s->binding[c];
        if (b == DESKTOP_RUN) map[c] = IM_RUN;
        else for (int f = 0; f < 16; f++) if (b == (1ull << f)) map[c] = (int8_t)f;
    }
    if (s->movement != 3) {
        map[0] = s->movement == 2 ? 12 : IM_LLEFT;
        map[2] = s->movement == 2 ? 14 : IM_LRIGHT;
        if (s->movement != 1) { map[13] = s->movement == 2 ? 13 : IM_LUP; map[1] = s->movement == 2 ? 15 : IM_LDOWN; }
    }
    int bad = im_parse(spec, im_name, desktop_remap_one, map, 1);
    for (int c = 0; c < DESKTOP_KEYS; c++) {
        int f = map[c];
        s->binding[c] = f >= 0 && f < 16 ? 1ull << f : f == IM_RUN ? DESKTOP_RUN : f == IM_SHAKE ? DM_BTN_SHAKE : 0;
        s->axis[c] = f >= IM_LUP && f <= IM_RRIGHT ? (int8_t)f : -1;
    }
    return bad;
}
static int desktop_mouse_bound(const desktop_input *s, int code) {
    return s->binding[code] || (s->axis[code] >= IM_LUP && s->axis[code] <= IM_RRIGHT);
}
static void desktop_camera_tick(desktop_input *s, double dt) {
    if (dt <= 0 || !isfinite(dt)) return;
    double x = s->dx, y = -s->dy; s->dx = s->dy = 0;
    s->quiet = x || y ? 0 : s->quiet + dt;
    // NxNative Launcher's radial deadzone compensation and 18 ms stop, normalized
    // to its 120 Hz ticker so event delivery frequency does not set the turn speed.
    if (s->quiet >= 0.018) { s->rx = s->ry = 0; return; }
    if (x || y) {
        double speed = hypot(x,y);
        double gain = s->gain > 0 ? s->gain : 1;
        double deadzone = s->gain > 0 ? s->deadzone : 3600.0 / DM_STICK_MAX;
        double deflection = fmin((deadzone * DM_STICK_MAX + speed * s->sensitivity * gain * 700 / (120 * dt)) / DM_STICK_MAX, 1);
        s->rx = x / speed * deflection;
        s->ry = y / speed * deflection;
        if (s->invert_y) s->ry = -s->ry;
    }
}
static uint64_t desktop_sample(desktop_input *s, int32_t axes[4]) {
    uint64_t buttons = 0;
    // Typing + on an ANSI keyboard uses Shift+=. Do not turn that modifier
    // into Sprint/Cancel, including the gap between releasing = and Shift.
    int shift = s->down[56] || s->down[60];
    if (!shift) s->plus_shift = 0;
    if (shift && s->down[24] && s->binding[24] == DM_BTN_PLUS) s->plus_shift = 1;
    for (int i = 0; i < DESKTOP_KEYS; i++) if (s->down[i] && !(s->plus_shift && (i == 56 || i == 60))) buttons |= s->binding[i];
    double scale = buttons & DESKTOP_RUN ? 1 : s->walk;
    axes[0] = axes[1] = 0;
    {
        int held[8] = {0};
        for (int c = 0; c < DESKTOP_KEYS; c++) if (s->down[c] && s->axis[c] >= IM_LUP && s->axis[c] <= IM_RRIGHT) held[s->axis[c] - IM_LUP] = 1;
        double x = held[3] - held[2], y = held[0] - held[1];
        double length = hypot(x,y);
        if (length > 1) { x /= length; y /= length; }
        axes[0] = (int32_t)(x * scale * DM_STICK_MAX); axes[1] = (int32_t)(y * scale * DM_STICK_MAX);
        axes[2] = held[7] != held[6] ? (held[7] - held[6]) * DM_STICK_MAX : (int32_t)(s->rx * DM_STICK_MAX);
        axes[3] = held[4] != held[5] ? (held[4] - held[5]) * DM_STICK_MAX : (int32_t)(s->ry * DM_STICK_MAX);
    }
    // Some games use the right stick for target selection during focus and
    // require a shoulder modifier for camera rotation. Apply it only to live
    // mouse motion, leaving keyboard right-stick target selection unchanged.
    if (s->look_focus && (buttons & s->look_focus) && (s->rx || s->ry)) buttons |= s->look_modifier;
    return buttons & ~DESKTOP_RUN;
}
