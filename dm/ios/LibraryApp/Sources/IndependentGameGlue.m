// Link only into a self-hosted game framework, never the shared launcher.
#import <UIKit/UIKit.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include "IndependentGameHost.h"
#include "dmsh_chain.h"
#include "front.h"
#include "loader_image.h"
#ifdef DM_MULTI_GAME
#include "game_profile_runtime.h"
#endif

#define DM_EXPORT __attribute__((used, visibility("default")))
DM_EXPORT const int dm_glue_version = TONTON_GAME_HOST_VERSION;
#ifndef DM_INDEPENDENT_SHADER_CHAIN
#define DM_INDEPENDENT_SHADER_CHAIN DMSH_CHAIN
#endif
DM_EXPORT const char *dm_glue_shader_chain(void) { return "b-" DM_INDEPENDENT_SHADER_CHAIN; }

int dm_main(int argc, char **argv);
UIViewController *front_ios_root(void);
void front_ios_audio_session(void);
void front_ios_focus_event(int event);
static char *game_argv[3];
static BOOL prepared;
static void *(*game_catalog)(void *returnBlock);

#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
DM_EXPORT const int dm_glue_shell_lifecycle = 1;
static void (*shelf_returned)(void *);
static void *shelf_context;
static pthread_t shelf_game_thread;
static BOOL shelf_started;
enum { SHELF_IDLE, SHELF_RETIRING, SHELF_COMMITTED };
static int shelf_state;

int dm_host_classic_can_return(void);
int dm_host_classic_retire_guest(int budget_ms);
int dm_host_classic_fence_for_shell(int budget_ms);
int dm_host_classic_release_for_shell(void);
int front_ios_classic_close_admission(void);
int front_ios_classic_wait_save_tasks(uint64_t timeout_ns);
void front_ios_classic_release_views(void);

DM_EXPORT void dm_glue_set_return(void (*returned)(void *), void *context) {
    shelf_returned = returned;
    shelf_context = context;
}

BOOL front_ios_classic_can_request_return(void) {
    return shelf_returned && dm_host_classic_can_return();
}

// Main only. A refusal before retirement leaves the running game intact.
// Once committed, hold the shelf closed unless every owner has acknowledged.
void front_ios_classic_request_return(void (^status)(NSString *, BOOL)) {
    if (!NSThread.isMainThread || !shelf_started || !front_ios_classic_can_request_return() ||
        shelf_state != SHELF_IDLE) {
        status(@"\u6E38\u620F\u6682\u65F6\u65E0\u6CD5\u5B89\u5168\u9000\u51FA\u3002", YES);
        return;
    }
    shelf_state = SHELF_RETIRING;
    status(@"\u6B63\u5728\u8FD4\u56DE\u6E38\u620F\u5323\u2026", NO);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int retired = dm_host_classic_retire_guest(5000);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!retired) {
                shelf_state = SHELF_IDLE;
                status(@"\u65E0\u6CD5\u5B89\u5168\u6682\u505C\u6E38\u620F\uFF0C\u8BF7\u7A0D\u540E\u518D\u8BD5\u3002", YES);
                return;
            }
            shelf_state = SHELF_COMMITTED;
            BOOL closed = front_ios_classic_close_admission();
            if (retired < 0 || !closed) {
                status(@"\u6E38\u620F\u672A\u5B8C\u6210\u9000\u51FA\uFF0C\u6682\u4E0D\u80FD\u5207\u6362\u3002", NO);
                return;
            }
            pthread_t thread = shelf_game_thread;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                int stopped = !pthread_join(thread, NULL) &&
                    front_ios_classic_wait_save_tasks(25ull * NSEC_PER_SEC) &&
                    dm_host_classic_fence_for_shell(25000) && dm_host_classic_release_for_shell();
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (!stopped) {
                        status(@"\u6E38\u620F\u672A\u5B8C\u6210\u9000\u51FA\uFF0C\u6682\u4E0D\u80FD\u5207\u6362\u3002", NO);
                        return;
                    }
                    front_ios_classic_release_views();
                    free(game_argv[0]); free(game_argv[1]);
                    game_argv[0] = game_argv[1] = NULL;
                    void (*returned)(void *) = shelf_returned;
                    void *context = shelf_context;
                    shelf_returned = NULL; shelf_context = NULL;
                    fprintf(stderr, "boot: classic guest, services and GPU released (pid %d)\n", getpid());
                    returned(context);
                });
            });
        });
    });
}
#endif

DM_EXPORT void dm_glue_set_catalog(void *(*catalog)(void *returnBlock)) {
    game_catalog = catalog;
}

UIViewController *TonTonInGameCatalogController(dispatch_block_t returned) {
    return game_catalog ? (__bridge_transfer UIViewController *)game_catalog((__bridge void *)returned) : nil;
}

#if !defined(DM_CLASSIC_SHELF_LIFECYCLE)
#include "DmGameMenu.h"
#include "hle.h"

__attribute__((weak)) int mtl_get_present_upscale(void) { return 0; }
__attribute__((weak)) int mtl_get_framegen(void) { return 0; }

void dm_prewarm_upload_schedule(void) {}
bool front_ios_hud_enabled_from_saved_choice(void) { return false; }

static UIMenu *tonton_touch_controls_menu(void) {
    int curScale = dm_pad_scale();
    const int scales[3] = {80, 100, 120};
    NSMutableArray<UIAction *> *scaleItems = [NSMutableArray array];
    for (int i = 0; i < 3; i++) {
        int pct = scales[i];
        UIAction *a = [UIAction actionWithTitle:[NSString stringWithFormat:@"%d%%", pct]
                                          image:nil identifier:nil handler:^(__kindof UIAction *s) { (void)s; dm_pad_scale_set(pct); }];
        a.state = curScale == pct ? UIMenuElementStateOn : UIMenuElementStateOff;
        [scaleItems addObject:a];
    }
    UIMenu *sizeMenu = [UIMenu menuWithTitle:@"\u6309\u952E\u5927\u5C0F" image:nil identifier:nil
                                     options:UIMenuOptionsSingleSelection children:scaleItems];

    int curOpacity = dm_pad_opacity();
    const int opacities[4] = {25, 50, 75, 100};
    NSMutableArray<UIAction *> *opacityItems = [NSMutableArray array];
    for (int i = 0; i < 4; i++) {
        int pct = opacities[i];
        UIAction *a = [UIAction actionWithTitle:[NSString stringWithFormat:@"%d%%", pct]
                                          image:nil identifier:nil handler:^(__kindof UIAction *s) { (void)s; dm_pad_opacity_set(pct); }];
        a.state = curOpacity == pct ? UIMenuElementStateOn : UIMenuElementStateOff;
        [opacityItems addObject:a];
    }
    UIMenu *opacityMenu = [UIMenu menuWithTitle:@"\u900F\u660E\u5EA6" image:nil identifier:nil
                                        options:UIMenuOptionsSingleSelection children:opacityItems];

    BOOL swapOn = dm_pad_swap_face();
    UIAction *swapAction = [UIAction actionWithTitle:@"\u4E92\u6362 A/B \u4E0E X/Y" image:nil identifier:nil
                                             handler:^(__kindof UIAction *s) { (void)s; dm_pad_swap_face_set(!swapOn); }];
    swapAction.state = swapOn ? UIMenuElementStateOn : UIMenuElementStateOff;

    NSArray<NSString *> *ctrlNames = @[@"\u5DE6\u6447\u6746", @"\u5341\u5B57\u952E", @"\u53F3\u6447\u6746", @"L3 / R3"];
    NSMutableArray<UIMenuElement *> *toggleItems = [NSMutableArray arrayWithObject:swapAction];
    for (int i = 0; i < 4; i++) {
        BOOL on = dm_pad_control_shown(i);
        UIAction *a = [UIAction actionWithTitle:ctrlNames[i] image:nil identifier:nil
                                        handler:^(__kindof UIAction *s) { (void)s; dm_pad_control_set(i, !on); }];
        a.state = on ? UIMenuElementStateOn : UIMenuElementStateOff;
        [toggleItems addObject:a];
    }

    NSMutableArray<UIMenuElement *> *groups = [NSMutableArray arrayWithObjects:
        [UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:@[sizeMenu, opacityMenu]],
        [UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:toggleItems],
        nil];
    if (dm_pad_custom_changed()) {
        UIAction *reset = [UIAction actionWithTitle:@"\u91CD\u7F6E\u89E6\u5C4F\u5E03\u5C40" image:nil identifier:nil
                                            handler:^(__kindof UIAction *s) { (void)s; dm_pad_custom_reset(); }];
        reset.attributes = UIMenuElementAttributesDestructive;
        [groups addObject:[UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:@[reset]]];
    }
    return [UIMenu menuWithTitle:@"\u89E6\u5C4F\u63A7\u5236" image:[UIImage systemImageNamed:@"gamecontroller"] identifier:nil options:0 children:groups];
}

static NSArray<UIMenuElement *> *tonton_game_menu_items(void) {
    NSMutableArray<UIMenuElement *> *items = [NSMutableArray array];

    // 1. Screenshot
    UIAction *shot = [UIAction actionWithTitle:@"\u622A\u56FE" image:[UIImage systemImageNamed:@"camera"] identifier:nil
                                       handler:^(__kindof UIAction *s) { (void)s; front_screenshot_take(); }];
    [items addObject:[UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:@[shot]]];

    // 2. Touch controls & Tap mode
    NSMutableArray<UIMenuElement *> *controls = [NSMutableArray array];
    if (dm_pad_tap_offered()) {
        BOOL tapOn = dm_pad_tap();
        UIAction *tap = [UIAction actionWithTitle:@"\u7EAF\u89E6\u5C4F\u6A21\u5F0F" image:[UIImage systemImageNamed:@"hand.tap"] identifier:nil
                                          handler:^(__kindof UIAction *s) { (void)s; dm_pad_tap_set(!tapOn); }];
        tap.state = tapOn ? UIMenuElementStateOn : UIMenuElementStateOff;
        [controls addObject:tap];
    }
    if (dm_pad_custom_offered()) {
        [controls addObject:tonton_touch_controls_menu()];
    }
    if (controls.count) {
        [items addObject:[UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:controls]];
    }

    // 3. Live graphics & performance toggles (MetalFX upscaling, Frame Generation, FPS, Metal HUD, Sound)
    static int s_fps_on = -1, s_hud_on = -1;
    if (s_fps_on < 0) { const char *e = getenv("DM_SHOW_FPS"); s_fps_on = e && atoi(e) != 0; }
    if (s_hud_on < 0) { const char *e = getenv("DM_METAL_HUD"); s_hud_on = e && atoi(e) != 0; }

    NSMutableArray<UIMenuElement *> *gfx = [NSMutableArray array];
    BOOL upOn = mtl_get_present_upscale() != 0;
    UIAction *upAct = [UIAction actionWithTitle:@"MetalFX \u8D85\u5206" image:[UIImage systemImageNamed:@"sparkles"] identifier:nil
                                        handler:^(__kindof UIAction *s) {
        (void)s;
        const char *nv = upOn ? "0" : "metalfx";
        setenv("DM_PRESENT_UPSCALE", nv, 1);
        dm_setting_live("DM_PRESENT_UPSCALE", nv);
    }];
    upAct.state = upOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    [gfx addObject:upAct];

    BOOL fgOn = mtl_get_framegen() != 0;
    UIAction *fgAct = [UIAction actionWithTitle:@"\u5E27\u751F\u6210 (30\u219260 fps)" image:[UIImage systemImageNamed:@"bolt.fill"] identifier:nil
                                        handler:^(__kindof UIAction *s) {
        (void)s;
        const char *nv = fgOn ? "0" : "1";
        setenv("DM_FRAMEGEN", nv, 1);
        dm_setting_live("DM_FRAMEGEN", nv);
    }];
    fgAct.state = fgOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    [gfx addObject:fgAct];

    BOOL fpsOn = s_fps_on != 0;
    UIAction *fpsAct = [UIAction actionWithTitle:@"\u663E\u793A\u5E27\u7387 (FPS)" image:[UIImage systemImageNamed:@"speedometer"] identifier:nil
                                         handler:^(__kindof UIAction *s) {
        (void)s;
        s_fps_on = !fpsOn;
        dm_setting_live("DM_SHOW_FPS", s_fps_on ? "1" : "0");
    }];
    fpsAct.state = fpsOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    [gfx addObject:fpsAct];

    BOOL hudOn = s_hud_on != 0;
    UIAction *hudAct = [UIAction actionWithTitle:@"Metal HUD" image:[UIImage systemImageNamed:@"chart.xyaxis.line"] identifier:nil
                                         handler:^(__kindof UIAction *s) {
        (void)s;
        s_hud_on = !hudOn;
        dm_setting_live("DM_METAL_HUD", s_hud_on ? "1" : "0");
    }];
    hudAct.state = hudOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    [gfx addObject:hudAct];

    BOOL muted = dm_audio_muted() != 0;
    UIAction *muteAct = [UIAction actionWithTitle:@"\u9759\u97F3" image:[UIImage systemImageNamed:muted ? @"speaker.slash.fill" : @"speaker.wave.2.fill"] identifier:nil
                                          handler:^(__kindof UIAction *s) {
        (void)s;
        dm_setting_live("DM_AUDIO_MUTE", muted ? "0" : "1");
    }];
    muteAct.state = muted ? UIMenuElementStateOn : UIMenuElementStateOff;
    [gfx addObject:muteAct];

    [items addObject:[UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:gfx]];

    // 4. Quit game (Switch-style confirmation prompt + clean save flush)
    UIMenu *quit = (__bridge_transfer UIMenu *)dm_quit_menu();
    if (quit) [items addObject:quit];
    return items;
}

void *dm_game_menu(void) {
    UIDeferredMenuElement *deferred = [UIDeferredMenuElement elementWithUncachedProvider:^(void (^completion)(NSArray<UIMenuElement *> *)) {
        completion(tonton_game_menu_items());
    }];
    return (__bridge_retained void *)[UIMenu menuWithTitle:@"" children:@[deferred]];
}
#endif

DM_EXPORT const char *dm_glue_start_game(const char *const *argv, int argc, const void *image) {
    if (prepared || argc != 2 || !argv || !argv[0] || !argv[1] || !image)
        return "Invalid or repeated game start.";
#ifdef DM_INDEPENDENT_GAME_TITLE
    const char *title = getenv("DM_LIBRARY_GAME_ID");
    if (!title || strcasecmp(title, DM_INDEPENDENT_GAME_TITLE))
        return "The selected game is not the one embedded in this engine.";
#ifdef DM_MULTI_GAME
    if (!dm_profile_select(DM_INDEPENDENT_GAME_TITLE)) return "The game's engine profile is missing.";
#endif
#endif
    game_argv[0] = strdup(argv[0]);
    game_argv[1] = strdup(argv[1]);
    if (!game_argv[0] || !game_argv[1] || !dm_set_game_image_header(image)) {
        free(game_argv[0]); free(game_argv[1]);
        game_argv[0] = game_argv[1] = NULL;
        return "Cannot initialize the game's signed module image.";
    }
    front_hud_env();
#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
    void dm_host_classic_set_shelf_owner(void);
    dm_host_classic_set_shelf_owner();
#endif
    dm_host_preload_start(2, game_argv);
    prepared = YES;
    return NULL;
}

DM_EXPORT void dm_glue_present_game(void *window) {
    if (!prepared || !window) return;
    UIWindow *target = (__bridge UIWindow *)window;
    UIViewController *game = front_ios_root();
    target.rootViewController = game;
    if (@available(iOS 16.0, *)) {
        [game setNeedsUpdateOfSupportedInterfaceOrientations];
        [target.windowScene requestGeometryUpdateWithPreferences:
            [[UIWindowSceneGeometryPreferencesIOS alloc] initWithInterfaceOrientations:UIInterfaceOrientationMaskLandscape]
            errorHandler:^(NSError *error) {
                fprintf(stderr, "boot: independent game landscape request: %s\n", error.localizedDescription.UTF8String);
            }];
    }
}

DM_EXPORT void dm_glue_focus_event(int event) {
    if (prepared) front_ios_focus_event(event);
}

static void *game_thread(void *arg) {
    (void)arg;
    static char alternate[65536];
    stack_t stack = {.ss_sp = alternate, .ss_size = sizeof alternate};
    sigaltstack(&stack, NULL);
    int status = dm_main(2, game_argv);
    fprintf(stderr, "boot: independent game returned %d\n", status);
    return NULL;
}

void front_ios_boot(void) {
    static BOOL started;
    if (!prepared || started) return;
    front_ios_audio_session();
    pthread_attr_t attr;
    if (pthread_attr_init(&attr)) return;
    pthread_t thread;
    int error = pthread_attr_setstacksize(&attr, 64u << 20);
    if (!error) error = pthread_create(&thread, &attr, game_thread, NULL);
    pthread_attr_destroy(&attr);
    if (error) {
        fprintf(stderr, "[RED] boot: independent game thread: %s\n", strerror(error));
        return;
    }
    started = YES;
#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
    if (front_ios_classic_can_request_return()) {
        shelf_game_thread = thread;
        shelf_started = YES;
        return;
    }
#endif
    pthread_detach(thread);
}

int front_ios_boot_ok(void) { return prepared; }
const char *front_ios_boot_message(void) { return NULL; }
const char *front_ios_device_check(void) { return NULL; }
int dm_locate_game_data(void) {
    const char *romfs = getenv("DM_ROMFS");
    struct stat st;
    return romfs && !stat(romfs, &st);
}
bool dm_show_launcher(void *controller, void (*done)(void)) {
    (void)controller; (void)done;
    return false;
}
