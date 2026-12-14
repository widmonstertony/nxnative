#import <Cocoa/Cocoa.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>
#include "TTGesture.h"

static void pointEvent(void *ctx, enum ra_pointer_event type, float x, float y) {
    SDL_Window *window = ctx;
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    if (w < 1 || h < 1)
        return;
    int px = (int)fmaxf(0, fminf(w - 1, x)), py = (int)fmaxf(0, fminf(h - 1, y));
    SDL_Event e = {0};
    if (type == RA_POINTER_MOVE) {
        e.motion.type = SDL_MOUSEMOTION;
        e.motion.windowID = SDL_GetWindowID(window);
        e.motion.x = px;
        e.motion.y = py;
        e.motion.which = 0x544f4e;
    } else {
        BOOL down = (type == RA_LEFT_DOWN || type == RA_RIGHT_DOWN);
        e.button.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        e.button.button =
            (type == RA_LEFT_DOWN || type == RA_LEFT_UP) ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT;
        e.button.windowID = SDL_GetWindowID(window);
        e.button.which = 0x544f4e;
        e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
        e.button.clicks = 1;
        e.button.x = px;
        e.button.y = py;
    }
    SDL_PushEvent(&e);
}
@interface TTDirect : NSGestureRecognizer <NSGestureRecognizerDelegate> {
    TTGesture _g;
    __strong id _ids[3];
    SDL_Window *_window;
}
- (void)attach:(SDL_Window *)win view:(NSView *)view;
@end
@implementation TTDirect
- (void)attach:(SDL_Window *)win view:(NSView *)view {
    _window = win;
    self.delegate = self;
    self.allowedTouchTypes = NSTouchTypeMaskDirect;
    self.delaysPrimaryMouseButtonEvents = YES;
    [view addGestureRecognizer:self];
    for (NSString *n in @[
             NSWindowDidResignKeyNotification, NSWindowWillCloseNotification,
             NSWindowWillStartLiveResizeNotification
         ])
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(lost:)
                                                     name:n
                                                   object:view.window];
}
- (void)clearTouches {
    ttCancel(&_g, pointEvent, _window);
    for (int i = 0; i < 3; i++)
        _ids[i] = nil;
}
- (void)lost:(NSNotification *)note {
    [self clearTouches];
    if (self.state == NSGestureRecognizerStateBegan || self.state == NSGestureRecognizerStateChanged)
        self.state = NSGestureRecognizerStateCancelled;
}
- (void)reset {
    [self clearTouches];
    [super reset];
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer *)r shouldAttemptToRecognizeWithEvent:(NSEvent *)ev {
    return ev.type == NSEventTypeDirectTouch || ev.type == NSEventTypeGesture;
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer *)r shouldReceiveTouch:(NSTouch *)t {
    return t.type == NSTouchTypeDirect && self.view &&
           NSPointInRect([t locationInView:self.view], self.view.bounds);
}
- (void)handle:(NSEvent *)ev phase:(NSTouchPhase)phase action:(enum ra_touch_phase)action {
    NSView *v = self.view;
    if (!v || v.bounds.size.width <= 0 || v.bounds.size.height <= 0) {
        [self lost:nil];
        return;
    }
    BOOL found = NO;
    for (NSTouch *t in [ev touchesMatchingPhase:phase inView:v]) {
        if (t.type != NSTouchTypeDirect)
            continue;
        int i = 0;
        for (; i < 3; i++)
            if ([_ids[i] isEqual:t.identity])
                break;
        if (action == RA_BEGIN) {
            if (i < 3)
                continue;
            for (i = 0; i < 3 && _ids[i]; i++) {
            }
            if (i == 3)
                continue;
            _ids[i] = t.identity;
        } else if (i == 3)
            continue;
        NSPoint p = [t locationInView:v];
        float x = p.x - NSMinX(v.bounds),
              y = v.isFlipped ? p.y - NSMinY(v.bounds) : NSMaxY(v.bounds) - p.y;
        ttFinger(&_g, pointEvent, _window, i + 1, action, x, y);
        if (action == RA_END)
            _ids[i] = nil;
        found = YES;
    }
    if (!found)
        return;
    if (!_ids[0] && !_ids[1] && !_ids[2])
        self.state = NSGestureRecognizerStateEnded;
    else
        self.state = self.state == NSGestureRecognizerStatePossible ? NSGestureRecognizerStateBegan
                                                                    : NSGestureRecognizerStateChanged;
}
- (void)touchesBeganWithEvent:(NSEvent *)e {
    [super touchesBeganWithEvent:e];
    [self handle:e phase:NSTouchPhaseBegan action:RA_BEGIN];
}
- (void)touchesMovedWithEvent:(NSEvent *)e {
    [super touchesMovedWithEvent:e];
    [self handle:e phase:NSTouchPhaseMoved action:RA_MOVE];
}
- (void)touchesEndedWithEvent:(NSEvent *)e {
    [super touchesEndedWithEvent:e];
    [self handle:e phase:NSTouchPhaseEnded action:RA_END];
}
- (void)touchesCancelledWithEvent:(NSEvent *)e {
    [super touchesCancelledWithEvent:e];
    [self lost:nil];
}
@end
int TTInstallDirect(SDL_Window *window) {
    SDL_SysWMinfo wm = {0};
    SDL_VERSION(&wm.version);
    if (!SDL_GetWindowWMInfo(window, &wm) || wm.subsystem != SDL_SYSWM_COCOA)
        return 0;
    NSView *v = wm.info.cocoa.window.contentView;
    if (!v)
        return 0;
    TTDirect *r = [[TTDirect alloc] initWithTarget:nil action:NULL];
    [r attach:window view:v];
    return [v.gestureRecognizers containsObject:r];
}
