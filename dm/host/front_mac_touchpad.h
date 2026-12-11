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
- (int)hitControl:(NSPoint)point;
- (touchpad_control)control:(int)index;
- (BOOL)performSettingAt:(NSPoint)point;
@end

enum { TP_GUEST = -1, TP_IGNORED = -2, TP_SETTING = -3 };
static NSString *touchpad_label(void) {
    NSString *language = NSLocale.preferredLanguages.firstObject ?: @"en";
    if ([language hasPrefix:@"zh-Hant"] || [language hasPrefix:@"zh-TW"] || [language hasPrefix:@"zh-HK"]) return @"\u89f8\u87a2\u6416\u687f\u8207\u6309\u9375";
    return [language hasPrefix:@"zh"] ? @"\u89e6\u5c4f\u6447\u6746\u4e0e\u6309\u952e" : @"Touchscreen sticks and buttons";
}
static NSRect touchpad_menu_rect(DmTouchPadView *view) {
    touchpad_control gear = [view control:TP_GEAR];
    CGFloat width = fmin(260, NSWidth(view.bounds) - 16);
    return NSMakeRect(gear.x - width / 2, gear.y - gear.radius - 53, width, 44);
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
- (NSView *)hitTest:(NSPoint)point { (void)point; return nil; }
- (BOOL)isOpaque { return NO; }
- (touchpad_control)control:(int)index {
    touchpad_control controls[TP_COUNT];
    touchpad_layout(NSWidth(self.bounds), NSHeight(self.bounds), controls);
    return controls[index];
}
- (int)hitControl:(NSPoint)point {
    if (self.settingsOpen && NSPointInRect(point, touchpad_menu_rect(self))) return TP_SETTING;
    touchpad_control controls[TP_COUNT];
    touchpad_layout(NSWidth(self.bounds), NSHeight(self.bounds), controls);
    return touchpad_hit(controls, point.x, point.y, self.controlsEnabled && !self.settingsOpen);
}
- (BOOL)performSettingAt:(NSPoint)point {
    if (!self.settingsOpen || !NSPointInRect(point, touchpad_menu_rect(self))) return NO;
    self.controlsEnabled = !self.controlsEnabled;
    self.settingsOpen = NO;
    CFStringRef domain = CFBundleGetIdentifier(CFBundleGetMainBundle());
    if (domain) {
        CFPreferencesSetAppValue(CFSTR("launcher.DM_TOUCH_GAMEPAD"), self.controlsEnabled ? CFSTR("1") : CFSTR("0"), domain);
        CFPreferencesAppSynchronize(domain);
    }
    [self setNeedsDisplay:YES];
    return YES;
}
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    touchpad_control controls[TP_COUNT];
    touchpad_layout(NSWidth(self.bounds), NSHeight(self.bounds), controls);
    for (int i = 0; i < (self.controlsEnabled ? TP_COUNT : 1); i++) {
        touchpad_control c = controls[i];
        NSRect face = NSMakeRect(c.x - c.radius, c.y - c.radius, 2 * c.radius, 2 * c.radius);
        NSBezierPath *circle = [NSBezierPath bezierPathWithOvalInRect:face];
        [[NSColor colorWithWhite:.03 alpha:i == TP_GEAR || (c.button && (g_touchpad_buttons & c.button)) ? .8 : .43] setFill];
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
        touchpad_text([NSString stringWithFormat:@"%@  %@", mark, touchpad_label()], NSInsetRect(menu, 12, 0), 14, NSTextAlignmentLeft);
    }
}
@end

static DmTouchPadView *g_touchpad_view;
static dm_touch g_mouse_touch, g_guest_contacts[15];
static int g_guest_count;
static void publish_guest_touch(void) {
    dm_touch points[16]; int count = 0;
    if (g_mouse_down) points[count++] = g_mouse_touch;
    memcpy(points + count, g_guest_contacts, g_guest_count * sizeof *points);
    dm_touch_set(points, count + g_guest_count);
}

@interface DmScreenContacts : NSGestureRecognizer <NSGestureRecognizerDelegate>
- (void)cancelContacts;
@end
@implementation DmScreenContacts {
    id<NSObject, NSCopying> _fingers[15];
    NSPoint _points[15];
    int _role[15];
    BOOL _sentGuest;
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
    for (int i = 0; i < 15; i++) {
        if (!_fingers[i]) continue;
        int role = _role[i];
        NSPoint p = _points[i];
        if (role == TP_GUEST && !NSIsEmptyRect(picture)) guest[count++] = game_touch_point((uint32_t)i + 1, picture, p);
        else if (role >= TP_FIRST_BUTTON) g_touchpad_buttons |= [g_touchpad_view control:role].button;
        else if (role == TP_LEFT || role == TP_RIGHT) {
            int index = role == TP_LEFT ? 0 : 1;
            if (!stick[index]) touchpad_stick([g_touchpad_view control:role], p.x, p.y, &g_touchpad_axes[2 * index]);
            stick[index] = YES;
        }
    }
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
    for (int i = 0; i < 15; i++) _fingers[i] = nil;
    [self publishContacts];
}
- (void)cancelContacts {
    [self clearContacts];
    if (self.state == NSGestureRecognizerStateBegan || self.state == NSGestureRecognizerStateChanged) self.state = NSGestureRecognizerStateCancelled;
}
- (void)reset { [super reset]; [self clearContacts]; }
- (void)touchesBeganWithEvent:(NSEvent *)event {
    [super touchesBeganWithEvent:event];
    BOOL found = NO;
    NSRect picture = game_picture_rect(self.view);
    for (NSTouch *touch in [event touchesMatchingPhase:NSTouchPhaseBegan inView:self.view]) {
        if (touch.type != NSTouchTypeDirect) continue;
        BOOL tracked = NO;
        for (int i = 0; i < 15; i++) tracked |= [_fingers[i] isEqual:touch.identity];
        if (tracked) continue;
        for (int i = 0; i < 15; i++) if (!_fingers[i]) {
            NSPoint point = [touch locationInView:self.view];
            int hit = [g_touchpad_view hitControl:point];
            BOOL allow = touchpad_allowed();
            _fingers[i] = touch.identity;
            _points[i] = point;
            if (!allow) _role[i] = TP_IGNORED;
            else if (hit != TP_GUEST) _role[i] = hit;
            else _role[i] = !g_touchpad_view.settingsOpen && NSPointInRect(point, picture) ? TP_GUEST : TP_IGNORED;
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
        for (int i = 0; i < 15; i++) if ([_fingers[i] isEqual:touch.identity]) _points[i] = [touch locationInView:self.view];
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
            if (_role[i] == TP_GEAR && hit == TP_GEAR && touchpad_allowed()) {
                g_touchpad_view.settingsOpen = !g_touchpad_view.settingsOpen;
                settingsAction = YES;
            } else if (_role[i] == TP_SETTING && hit == TP_SETTING && touchpad_allowed()) {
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
        const char *enabled = getenv("DM_TOUCH_GAMEPAD");
        g_touchpad_view.controlsEnabled = enabled && atoi(enabled) != 0;
        [view addSubview:g_touchpad_view];
        g_screen_contacts = [[DmScreenContacts alloc] initWithTarget:nil action:NULL];
        g_screen_contacts.allowedTouchTypes = NSTouchTypeMaskDirect;
        g_screen_contacts.delegate = g_screen_contacts;
        [view addGestureRecognizer:g_screen_contacts];
    }
}
