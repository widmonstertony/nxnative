#import "TTDirect.m"
#include <assert.h>
int main(void) {
    @autoreleasepool {
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
        assert(SDL_Init(SDL_INIT_VIDEO) == 0);
        SDL_Window *w = SDL_CreateWindow("TonTon touch test", 0, 0, 640, 480,
                                         SDL_WINDOW_HIDDEN | SDL_WINDOW_ALLOW_HIGHDPI);
        assert(w && TTInstallDirect(w));
        SDL_SysWMinfo wm = {0};
        SDL_VERSION(&wm.version);
        assert(SDL_GetWindowWMInfo(w, &wm));
        NSView *v = wm.info.cocoa.window.contentView;
        assert([v.gestureRecognizers.lastObject isKindOfClass:TTDirect.class]);
        assert(v.gestureRecognizers.lastObject.allowedTouchTypes == NSTouchTypeMaskDirect);
        TTGesture g = {0};
        ttFinger(&g, pointEvent, w, 1, RA_BEGIN, 130, 60);
        ttFinger(&g, pointEvent, w, 1, RA_END, 130, 60);
        ttFinger(&g, pointEvent, w, 1, RA_BEGIN, 80, 30);
        ttFinger(&g, pointEvent, w, 2, RA_BEGIN, 180, 90);
        ttFinger(&g, pointEvent, w, 2, RA_END, 180, 90);
        ttFinger(&g, pointEvent, w, 1, RA_END, 80, 30);
        SDL_Event e;
        int buttons = 0, motion = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_MOUSEMOTION && e.motion.which == 0x544f4e)
                motion++;
            if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
                assert(e.button.type == (buttons % 2 ? SDL_MOUSEBUTTONUP : SDL_MOUSEBUTTONDOWN));
                assert(e.button.button == (buttons < 2 ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT));
                assert(e.button.x == 130 && e.button.y == 60);
                buttons++;
            }
        }
        printf("AppKit direct only, SDL buttons=%d motions=%d\n", buttons, motion);
        assert(buttons == 4 && motion == 2);
        SDL_DestroyWindow(w);
        SDL_Quit();
        return 0;
    }
}
