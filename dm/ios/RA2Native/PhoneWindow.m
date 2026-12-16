#import <UIKit/UIKit.h>

// Called synchronously by the host around the SDL entry point on the UIKit thread.
static UIWindow *hostWindow;

void TTBindHostWindow(void *window) {
    hostWindow = (__bridge UIWindow *)window;
}

UIWindow *TTGameHostWindow(void) {
    return hostWindow;
}
