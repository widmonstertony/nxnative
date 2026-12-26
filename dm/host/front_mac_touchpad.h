// The Mac overlay uses the same Nintendo button bits and stick range as the iOS pad.
// One recognizer routes each direct contact either to a control or to the guest touch screen.
#import "front_mac_touchpad_layout.h"

static BOOL touchpad_allowed(void) {
    return g_in.kbd_on && !cp_blocks_input(g_cp.phase) && !hq_blocks_input(g_hq.phase);
}
static NSRect game_picture_rect(NSView *view) {
    NSRect b = view.bounds;
    double w = NSWidth(b), h = NSHeight(b), aspect = g_picture_aspect;
    if (w <= 0 || h <= 0) return NSZeroRect;
    if (w / h > aspect) w = h * aspect; else h = w / aspect;
    return NSMakeRect(NSMidX(b) - w / 2, NSMidY(b) - h / 2, w, h);
}
static dm_touch game_touch_point(uint32_t slot, NSRect picture, NSPoint p) {
    return (dm_touch){slot, (float)fmin(fmax((p.x - NSMinX(picture)) / NSWidth(picture), 0), .999),
                      (float)fmin(fmax((NSMaxY(picture) - p.y) / NSHeight(picture), 0), .999)};
}

@interface DmTouchPadView : NSView
@property(nonatomic) BOOL controlsEnabled;
@property(nonatomic) BOOL settingsOpen;
@property(nonatomic) BOOL swapAB;
@property(nonatomic) BOOL swapXY;
@property(nonatomic) BOOL swipeEnabled;
@property(nonatomic) NSPoint leftOrigin;
@property(nonatomic) BOOL leftStickDown;
@property(nonatomic) BOOL positionalMoves;
@property(nonatomic) uint64_t pressedLabels;
- (BOOL)usesSwipe;
- (int)hitControl:(NSPoint)point;
- (touchpad_control)control:(int)index;
- (BOOL)performSettingAt:(NSPoint)point;
@end

enum { TP_GUEST = -1, TP_IGNORED = -2, TP_SETTING = -3, TP_QUIT = -4, TP_SWIPE_SETTING = -5, TP_CAMERA = -6 };
static NSString *touchpad_string(NSString *en, NSString *hans, NSString *hant) {
    NSString *language = NSLocale.preferredLanguages.firstObject ?: @"en";
    if ([language hasPrefix:@"zh-Hant"] || [language hasPrefix:@"zh-TW"] || [language hasPrefix:@"zh-HK"]) return hant;
    return [language hasPrefix:@"zh"] ? hans : en;
}
static NSString *touchpad_quit_label(void) {
    return touchpad_string(@"Quit Game", @"\u9000\u51fa\u6e38\u620f", @"\u9000\u51fa\u904a\u6232");
}
static NSAlert *touchpad_quit_alert(void) {
    NSAlert *alert = [NSAlert new];
    alert.messageText = touchpad_string(@"Quit this game?", @"\u9000\u51fa\u5f53\u524d\u6e38\u620f\uff1f", @"\u9000\u51fa\u76ee\u524d\u7684\u904a\u6232\uff1f");
    alert.informativeText = touchpad_string(@"Unsaved progress will be lost.", @"\u672a\u4fdd\u5b58\u7684\u8fdb\u5ea6\u5c06\u4e22\u5931\u3002", @"\u5c1a\u672a\u5132\u5b58\u7684\u9032\u5ea6\u5c07\u6703\u907a\u5931\u3002");
    [alert addButtonWithTitle:touchpad_string(@"Cancel", @"\u53d6\u6d88", @"\u53d6\u6d88")];
    NSButton *quit = [alert addButtonWithTitle:touchpad_quit_label()];
    quit.keyEquivalent = @"";
    quit.hasDestructiveAction = YES;
    return alert;
}
static void touchpad_confirm_quit(void) {
    // Finish routing the contact before the modal loop releases game inputs.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!touchpad_allowed() || !g_win.isKeyWindow || g_text_box || NSApp.modalWindow) return;
        input_modal_begin();
        NSModalResponse response = err_dialog_run(touchpad_quit_alert(), g_win);
        input_modal_end();
        if (response == NSAlertSecondButtonReturn) [NSApp terminate:nil]; // same shutdown as Command-Q
    });
}
static NSRect touchpad_menu_rect(DmTouchPadView *view) {
    touchpad_control gear = [view control:TP_GEAR];
    CGFloat width = fmin(280, NSWidth(view.bounds) - 16);
    CGFloat height = view.controlsEnabled ? 132 : 88;
    return NSMakeRect(gear.x - width / 2, gear.y - gear.radius - 9 - height, width, height);
}
static int touchpad_menu_hit(NSRect menu, NSPoint point) {
    if (!NSPointInRect(point, menu)) return TP_GUEST;
    if (point.y >= NSMaxY(menu) - 44) return TP_SETTING;
    return point.y < NSMinY(menu) + 44 ? TP_QUIT : TP_SWIPE_SETTING;
}
static void touchpad_text(NSString *label, NSRect rect, CGFloat size, NSTextAlignment alignment) {
    NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
    style.alignment = alignment;
    NSDictionary *attrs = @{NSFontAttributeName:[NSFont systemFontOfSize:size weight:NSFontWeightSemibold],
                            NSForegroundColorAttributeName:NSColor.whiteColor, NSParagraphStyleAttributeName:style};
    CGFloat height = [label sizeWithAttributes:attrs].height;
    [label drawInRect:NSMakeRect(NSMinX(rect), NSMidY(rect) - height / 2, NSWidth(rect), height + 1) withAttributes:attrs];
}
@implementation DmTouchPadView
// Direct touch sends right-stick input independently of mouse capture.
- (BOOL)usesSwipe { return self.controlsEnabled && self.swipeEnabled; }
- (NSView *)hitTest:(NSPoint)point { (void)point; return nil; }
- (BOOL)isOpaque { return NO; }
- (touchpad_control)control:(int)index {
    touchpad_control controls[TP_COUNT];
    touchpad_layout(NSWidth(self.bounds), NSHeight(self.bounds), self.swapAB, self.swapXY, self.usesSwipe, controls);
    if (index == TP_LEFT && self.usesSwipe) {
        controls[index].x = self.leftOrigin.x;
        controls[index].y = self.leftOrigin.y;
    }
    return controls[index];
}
- (int)hitControl:(NSPoint)point {
    if (self.settingsOpen) {
        int row = touchpad_menu_hit(touchpad_menu_rect(self), point);
        if (row != TP_GUEST) return row;
    }
    touchpad_control controls[TP_COUNT];
    touchpad_layout(NSWidth(self.bounds), NSHeight(self.bounds), self.swapAB, self.swapXY, self.usesSwipe, controls);
    int hit = touchpad_hit(controls, point.x, point.y, self.controlsEnabled && !self.settingsOpen);
    // Buttons and the gear keep priority. Neither fixed stick claims a
    // contact in the black bars when the two free-touch zones are enabled.
    if (self.usesSwipe && !self.settingsOpen && (hit == TP_GUEST || hit == TP_LEFT || hit == TP_RIGHT)) {
        NSRect picture = game_picture_rect(self);
        if (!NSPointInRect(point, picture)) return TP_GUEST;
        return point.x < NSMidX(picture) ? TP_LEFT : TP_CAMERA;
    }
    return hit;
}
- (BOOL)performSettingAt:(NSPoint)point {
    if (!self.settingsOpen) return NO;
    int row = touchpad_menu_hit(touchpad_menu_rect(self), point);
    if (row == TP_GUEST) return NO;
    if (row == TP_QUIT) {
        self.settingsOpen = NO;
        [self setNeedsDisplay:YES];
        touchpad_confirm_quit();
        return YES;
    }
    if (row == TP_SWIPE_SETTING) self.swipeEnabled = !self.swipeEnabled;
    else self.controlsEnabled = !self.controlsEnabled;
    self.settingsOpen = NO;
    CFStringRef domain = CFBundleGetIdentifier(CFBundleGetMainBundle());
    if (domain) {
        if (row == TP_SWIPE_SETTING)
            CFPreferencesSetAppValue(CFSTR("TonTonSwipeCamera"), self.swipeEnabled ? kCFBooleanTrue : kCFBooleanFalse, domain);
        else CFPreferencesSetAppValue(CFSTR("launcher.DM_TOUCH_GAMEPAD"), self.controlsEnabled ? CFSTR("1") : CFSTR("0"), domain);
        CFPreferencesAppSynchronize(domain);
    }
    [self setNeedsDisplay:YES];
    return YES;
}
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    touchpad_control controls[TP_COUNT];
    touchpad_layout(NSWidth(self.bounds), NSHeight(self.bounds), self.swapAB, self.swapXY, self.usesSwipe, controls);
    for (int i = 0; i < (self.controlsEnabled ? TP_COUNT : 1); i++) {
        if (i == TP_RIGHT && self.usesSwipe) continue;
        touchpad_control c = controls[i];
        if (i == TP_LEFT && self.usesSwipe) {
            if (!self.leftStickDown || self.settingsOpen) continue;
            c = [self control:TP_LEFT];
        }
        NSRect face = NSMakeRect(c.x - c.radius, c.y - c.radius, 2 * c.radius, 2 * c.radius);
        NSBezierPath *circle = [NSBezierPath bezierPathWithOvalInRect:face];
        [[NSColor colorWithWhite:.03 alpha:i == TP_GEAR || (c.button && (self.pressedLabels & c.button)) ? .8 : .43] setFill];
        [circle fill];
        [[NSColor colorWithWhite:1 alpha:.54] setStroke];
        circle.lineWidth = 1.2; [circle stroke];
        if (i == TP_GEAR) {
            touchpad_text(@"\u2699\ufe0e", face, c.radius * 1.25, NSTextAlignmentCenter);
        } else if (i == TP_LEFT || i == TP_RIGHT) {
            int axis = i == TP_LEFT ? 0 : 2;
            double x = c.x + c.radius * .52 * g_touchpad_axes[axis] / DM_STICK_MAX;
            double y = c.y + c.radius * .52 * g_touchpad_axes[axis + 1] / DM_STICK_MAX;
            [[NSColor colorWithWhite:1 alpha:.68] setFill];
            [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - c.radius*.34, y - c.radius*.34, c.radius*.68, c.radius*.68)] fill];
        } else touchpad_text(@(c.label), face, c.radius * .78, NSTextAlignmentCenter);
    }
    if (self.settingsOpen) {
        NSRect menu = touchpad_menu_rect(self);
        [[NSColor colorWithWhite:.09 alpha:.95] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:menu xRadius:10 yRadius:10] fill];
        NSString *mark = self.controlsEnabled ? @"\u2611" : @"\u2610";
        NSRect toggle, quit, middle;
        NSDivideRect(menu, &toggle, &middle, 44, NSMaxYEdge);
        NSRect rest = middle;
        NSDivideRect(rest, &quit, &middle, 44, NSMinYEdge);
        [[NSColor colorWithWhite:1 alpha:.22] setFill];
        NSRectFill(NSMakeRect(NSMinX(menu)+12, NSMinY(toggle), NSWidth(menu)-24, 1));
        if (!NSIsEmptyRect(middle)) {
            NSRectFill(NSMakeRect(NSMinX(menu)+12, NSMaxY(quit), NSWidth(menu)-24, 1));
            NSString *camera = touchpad_string(@"Floating left stick, swipe right", @"左侧浮动摇杆，右侧滑动转视角", @"左側浮動搖桿，右側滑動轉視角");
            touchpad_text([NSString stringWithFormat:@"%@  %@", self.swipeEnabled ? @"\u2611" : @"\u2610", camera], NSInsetRect(middle, 12, 0), 14, NSTextAlignmentLeft);
        }
        NSString *label = touchpad_string(@"Touchscreen sticks and buttons", @"\u89e6\u5c4f\u6447\u6746\u4e0e\u6309\u952e", @"\u89f8\u87a2\u6416\u687f\u8207\u6309\u9375");
        touchpad_text([NSString stringWithFormat:@"%@  %@", mark, label], NSInsetRect(toggle, 12, 0), 14, NSTextAlignmentLeft);
        touchpad_text([@"\u23fb  " stringByAppendingString:touchpad_quit_label()], NSInsetRect(quit, 12, 0), 14, NSTextAlignmentLeft);
    }
}
@end

static DmTouchPadView *g_touchpad_view;
static dm_touch g_mouse_touch, g_pinch_second, g_guest_contacts[15];
static int g_guest_count;
static void publish_guest_touch(void) {
    dm_touch points[16]; int count = 0;
    if (g_mouse_down) points[count++] = g_mouse_touch;
    // Real contacts have IDs 1..15. Mirror a right-click only when a slot is free.
    if (g_mouse_down == 2 && g_guest_count < 15)
        points[count++] = (dm_touch){16, fminf(1 - g_mouse_touch.x, 0.999f), fminf(1 - g_mouse_touch.y, 0.999f)};
    if (g_mouse_down == 3 && g_guest_count < 15) points[count++] = g_pinch_second;
    memcpy(points + count, g_guest_contacts, g_guest_count * sizeof *points);
    dm_touch_set(points, count + g_guest_count);
}

#include <pthread.h>
#include <time.h>

// AppKit accumulates actual travel. Only the first controller sample of each
// guest frame spends it. Do not replay a velocity on a display-link timer.
static pthread_mutex_t swipe_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    double x, y, deadzone, period;
    uint64_t frame, poll, moved, focus, modifier;
    int32_t rx, ry;
} swipe;
static const uint64_t swipe_stale_ns = 50000000;
static uint64_t swipe_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void swipe_clear_locked(void) {
    swipe.x = swipe.y = 0;
    swipe.rx = swipe.ry = 0;
    swipe.moved = 0;
}
static void swipe_cancel(void) {
    pthread_mutex_lock(&swipe_lock);
    swipe_clear_locked();
    pthread_mutex_unlock(&swipe_lock);
}
void dm_mac_swipe_sample(uint64_t frame, int32_t *x, int32_t *y, uint64_t *buttons);
void dm_mac_swipe_sample(uint64_t frame, int32_t *x, int32_t *y, uint64_t *buttons) {
    pthread_mutex_lock(&swipe_lock);
    uint64_t now = swipe_now();
    if (now - swipe.moved > swipe_stale_ns) swipe_clear_locked();
    if (!swipe.poll || frame != swipe.frame || now - swipe.poll > swipe_stale_ns) {
        // Estimate the duration of one stick sample, never smooth finger
        // positions. The display may present extra generated frames.
        if (!swipe.period) swipe.period = 1.0/60;
        if (swipe.poll && frame > swipe.frame) {
            double dt = (now - swipe.poll) * 1e-9 / (frame - swipe.frame);
            if (dt >= 1./160 && dt <= 1./22)
                swipe.period += (dt - swipe.period) * 0.25;
        }
        swipe.poll = now;
        swipe.frame = frame;
        double distance = hypot(swipe.x, swipe.y);
        swipe.rx = swipe.ry = 0;
        if (distance > 0) {
            // Apply radial deadzone compensation once. Discard any excess
            // past full stick so a fast flick cannot leave queued rotation.
            double tilt = swipe.deadzone + (1 - swipe.deadzone) * fmin(1, distance / swipe.period);
            swipe.rx = (int32_t)lround(DM_STICK_MAX * (swipe.x / distance) * tilt);
            swipe.ry = (int32_t)lround(DM_STICK_MAX * (swipe.y / distance) * tilt);
        }
        swipe.x = swipe.y = 0;
    }
    *x = swipe.rx;
    *y = swipe.ry;
    if ((*x || *y) && (*buttons & swipe.focus)) *buttons |= swipe.modifier;
    pthread_mutex_unlock(&swipe_lock);
}

// Read held inputs without consuming controller press latches.
extern int dm_mac_focus_held(void) __attribute__((weak_import));
@interface DmScreenContacts : NSGestureRecognizer <NSGestureRecognizerDelegate>
- (void)cancelContacts;
@end
@implementation DmScreenContacts {
    id<NSObject, NSCopying> _fingers[15];
    NSPoint _points[15];
    int _role[15];
    uint64_t _pressed[15];
    BOOL _sentGuest;
}
- (void)moveCameraFrom:(NSPoint)previous to:(NSPoint)point {
    NSRect picture = game_picture_rect(self.view);
    if (NSIsEmptyRect(picture) || NSEqualPoints(previous, point)) return;
    // Fixed full-stick seconds per picture height, with the game's own
    // sensitivity and Y direction. No event-rate gain or velocity curve.
    double scale = g_desktop.sensitivity * g_desktop.gain / NSHeight(picture);
    double x = (point.x - previous.x) * scale;
    double y = (point.y - previous.y) * scale * (g_desktop.invert_y ? -1 : 1);
    if (!isfinite(x) || !isfinite(y)) { swipe_cancel(); return; }
    pthread_mutex_lock(&swipe_lock);
    uint64_t now = swipe_now();
    if (now - swipe.moved > swipe_stale_ns) swipe_clear_locked();
    swipe.x += x;
    swipe.y += y;
    swipe.moved = now;
    swipe.deadzone = g_desktop.deadzone;
    swipe.focus = g_touchpad_buttons & g_desktop.look_focus;
    swipe.modifier = g_desktop.look_modifier;
    pthread_mutex_unlock(&swipe_lock);
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer *)recognizer shouldAttemptToRecognizeWithEvent:(NSEvent *)event {
    (void)recognizer;
    return event.type == NSEventTypeDirectTouch || event.type == NSEventTypeGesture;
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer *)recognizer shouldReceiveTouch:(NSTouch *)touch {
    NSView *view = recognizer.view;
    if (!view || touch.type != NSTouchTypeDirect) return NO;
    return [view hitTest:[view convertPoint:[touch locationInView:view] toView:view.superview]] == view;
}
- (void)publishContacts {
    dm_touch guest[15]; int count = 0;
    NSRect picture = game_picture_rect(self.view);
    g_touchpad_buttons = 0;
    memset(g_touchpad_axes, 0, sizeof g_touchpad_axes);
    BOOL stick[2] = {NO, NO};
    uint64_t labels = 0;
    // Z-A shows moves in the Switch diamond while targeting. Resolve the
    // whole touch batch first: a simultaneous ZL may occupy a later slot.
    BOOL focus = NO;
    if (g_touchpad_view.positionalMoves) {
        focus = dm_mac_focus_held && dm_mac_focus_held();
        for (int j = 0; j < 15; j++)
            if (_fingers[j] && _role[j] >= TP_FIRST_BUTTON &&
                [g_touchpad_view control:_role[j]].button == DM_BTN_ZL) focus = YES;
    }
    for (int i = 0; i < 15; i++) {
        if (!_fingers[i]) continue;
        int role = _role[i];
        NSPoint p = _points[i];
        if (role == TP_GUEST && !NSIsEmptyRect(picture)) guest[count++] = game_touch_point((uint32_t)i + 1, picture, p);
        else if (role >= TP_FIRST_BUTTON) {
            uint64_t label = [g_touchpad_view control:role].button;
            labels |= label;
            // Latch the guest action through release, so releasing focus
            // first cannot issue a second command or a menu confirmation.
            if (!_pressed[i]) {
                uint64_t action = label;
                if (focus && g_touchpad_view.swapAB && (label & (DM_BTN_A | DM_BTN_B)))
                    action = label == DM_BTN_A ? DM_BTN_B : DM_BTN_A;
                if (focus && g_touchpad_view.swapXY && (label & (DM_BTN_X | DM_BTN_Y)))
                    action = label == DM_BTN_X ? DM_BTN_Y : DM_BTN_X;
                _pressed[i] = action;
            }
            g_touchpad_buttons |= _pressed[i];
        }
        else if (role == TP_LEFT || role == TP_RIGHT) {
            int index = role == TP_LEFT ? 0 : 1;
            if (!stick[index]) touchpad_stick([g_touchpad_view control:role], p.x, p.y, &g_touchpad_axes[2 * index]);
            stick[index] = YES;
        }
    }
    g_touchpad_view.pressedLabels = labels;
    g_touchpad_view.leftStickDown = stick[0];
    if (count || _sentGuest) {
        memcpy(g_guest_contacts, guest, count * sizeof *guest);
        g_guest_count = count;
        publish_guest_touch();
    }
    _sentGuest = count > 0;
    push();
    [g_touchpad_view setNeedsDisplay:YES];
}
- (void)clearContacts {
    memset(_pressed, 0, sizeof _pressed);
    for (int i = 0; i < 15; i++) _fingers[i] = nil;
    [self publishContacts];
}
- (void)cancelContacts {
    swipe_cancel();
    [self clearContacts];
    if (self.state == NSGestureRecognizerStateBegan || self.state == NSGestureRecognizerStateChanged) self.state = NSGestureRecognizerStateCancelled;
}
- (void)reset {
    // Normal lift may have a last, unpolled fraction of a frame. It can
    // be spent once. Interrupted gestures must not move the next view.
    for (int i = 0; i < 15; i++) if (_fingers[i] && _role[i] == TP_CAMERA) swipe_cancel();
    [super reset];
    [self clearContacts];
}
- (int)claimControlAt:(NSPoint)point {
    if (!touchpad_allowed()) return TP_IGNORED;
    int hit = [g_touchpad_view hitControl:point];
    if (hit == TP_CAMERA || (hit == TP_LEFT && g_touchpad_view.usesSwipe)) {
        // One finger owns its zone until release, even after crossing the
        // midpoint. Extra contacts cannot steal the origin or take over later.
        for (int j = 0; j < 15; j++)
            if (_fingers[j] && _role[j] == hit) return TP_IGNORED;
        if (hit == TP_LEFT) g_touchpad_view.leftOrigin = point;
    }
    if (hit == TP_GUEST && (g_touchpad_view.settingsOpen || !NSPointInRect(point, game_picture_rect(self.view))))
        return TP_IGNORED;
    return hit;
}
- (void)touchesBeganWithEvent:(NSEvent *)event {
    [super touchesBeganWithEvent:event];
    BOOL found = NO;
    for (NSTouch *touch in [event touchesMatchingPhase:NSTouchPhaseBegan inView:self.view]) {
        if (touch.type != NSTouchTypeDirect) continue;
        BOOL tracked = NO;
        for (int i = 0; i < 15; i++) tracked |= [_fingers[i] isEqual:touch.identity];
        if (tracked) continue;
        for (int i = 0; i < 15; i++) if (!_fingers[i]) {
            NSPoint point = [touch locationInView:self.view];
            _pressed[i] = 0;
            _role[i] = [self claimControlAt:point];
            _fingers[i] = touch.identity;
            _points[i] = point;
            found = YES;
            break;
        }
    }
    if (!found) return;
    self.state = self.state == NSGestureRecognizerStatePossible ? NSGestureRecognizerStateBegan : NSGestureRecognizerStateChanged;
    [self publishContacts];
}
- (void)touchesMovedWithEvent:(NSEvent *)event {
    [super touchesMovedWithEvent:event];
    if (!touchpad_allowed()) { [self cancelContacts]; return; }
    if (self.state != NSGestureRecognizerStateBegan && self.state != NSGestureRecognizerStateChanged) return;
    for (NSTouch *touch in [event touchesMatchingPhase:NSTouchPhaseMoved inView:self.view])
        for (int i = 0; i < 15; i++) if ([_fingers[i] isEqual:touch.identity]) {
            NSPoint point = [touch locationInView:self.view];
            if (_role[i] == TP_CAMERA) [self moveCameraFrom:_points[i] to:point];
            _points[i] = point;
        }
    self.state = NSGestureRecognizerStateChanged;
    [self publishContacts];
}
- (void)touchesEndedWithEvent:(NSEvent *)event {
    [super touchesEndedWithEvent:event];
    if (self.state != NSGestureRecognizerStateBegan && self.state != NSGestureRecognizerStateChanged) return;
    BOOL settingsAction = NO;
    for (NSTouch *touch in [event touchesMatchingPhase:NSTouchPhaseEnded inView:self.view]) {
        for (int i = 0; i < 15; i++) if ([_fingers[i] isEqual:touch.identity]) {
            _fingers[i] = nil;
            NSPoint point = [touch locationInView:self.view];
            int hit = [g_touchpad_view hitControl:point];
            if (_role[i] == TP_CAMERA && touchpad_allowed()) [self moveCameraFrom:_points[i] to:point];
            if (_role[i] == TP_GEAR && hit == TP_GEAR && touchpad_allowed()) {
                mouse_capture_end();
                g_touchpad_view.settingsOpen = !g_touchpad_view.settingsOpen;
                settingsAction = YES;
            } else if ((_role[i] == TP_SETTING || _role[i] == TP_SWIPE_SETTING || _role[i] == TP_QUIT) && hit == _role[i] && touchpad_allowed()) {
                settingsAction |= [g_touchpad_view performSettingAt:point];
            } else if (_role[i] == TP_IGNORED && g_touchpad_view.settingsOpen) {
                g_touchpad_view.settingsOpen = NO;
                settingsAction = YES;
            }
            break;
        }
    }
    if (settingsAction) { [self cancelContacts]; return; }
    BOOL active = NO;
    for (int i = 0; i < 15; i++) active |= _fingers[i] != nil;
    self.state = active ? NSGestureRecognizerStateChanged : NSGestureRecognizerStateEnded;
    [self publishContacts];
}
- (void)touchesCancelledWithEvent:(NSEvent *)event {
    [super touchesCancelledWithEvent:event]; [self cancelContacts];
}
@end

static DmScreenContacts *g_screen_contacts;
static void touchpad_release(void) {
    [g_screen_contacts cancelContacts];
    if (g_mouse_down) { g_mouse_down = 0; publish_guest_touch(); }
}
static void touchpad_attach(NSView *view) {
    if (@available(macOS 27.0, *)) {
        g_touchpad_view = [[DmTouchPadView alloc] initWithFrame:view.bounds];
        g_touchpad_view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        const char *ab = getenv("DM_PAD_SWAP_AB"), *xy = getenv("DM_PAD_SWAP_XY");
        g_touchpad_view.positionalMoves = [[[NSBundle.mainBundle objectForInfoDictionaryKey:@"DMTitleID"] uppercaseString] isEqualToString:@"0100F43008C44000"];
        g_touchpad_view.swapAB = ab && atoi(ab);
        g_touchpad_view.swapXY = xy && atoi(xy);
        CFStringRef domain = CFBundleGetIdentifier(CFBundleGetMainBundle());
        Boolean explicitChoice = false;
        BOOL swipe = domain && CFPreferencesGetAppBooleanValue(CFSTR("TonTonSwipeCamera"), domain, &explicitChoice);
        g_touchpad_view.swipeEnabled = !explicitChoice || swipe;
        const char *enabled = getenv("DM_TOUCH_GAMEPAD");
        g_touchpad_view.controlsEnabled = enabled && atoi(enabled) != 0;
        [view addSubview:g_touchpad_view];
        g_screen_contacts = [[DmScreenContacts alloc] initWithTarget:nil action:NULL];
        g_screen_contacts.allowedTouchTypes = NSTouchTypeMaskDirect;
        g_screen_contacts.delegate = g_screen_contacts;
        [view addGestureRecognizer:g_screen_contacts];
    }
}
