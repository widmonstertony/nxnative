#include <TargetConditionals.h>
#if !defined(DM_NVN_MODERN_RENDERER) && defined(DM_CLASSIC_SHELF_LIFECYCLE) && !defined(DM_OOT_LEGACY_RENDERER) && !defined(DM_RETAINED_CURRENT_HOST)
#include "front_ios_legacy.inc"
#else
// iOS front end (the iOS implementation of front.h): a Metal view of the picture's shape (16:9, or what the game presents: front_picture_shape) + a full-screen virtual gamepad layer (DmGamepad.m). Where they go is DmLayout.h's: in landscape the picture
// is centered (black bars) and the controls are drawn over it; in portrait, or on an iPhone Duo half folded, the picture sits above the controls. With a TV connected the Metal view
// is on the TV and the phone shows the pad (DmTVSceneDelegate).
// The host runs on the big-stack thread started by main.m; front_run runs the guest directly on the calling thread.
#import <UIKit/UIKit.h>
#import <UserNotifications/UserNotifications.h>
#import <Photos/Photos.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <QuartzCore/CAMetalLayer.h>
#import <Metal/Metal.h>
#import <AVFAudio/AVFAudio.h>
#include <errno.h>
#include <stdatomic.h>   // g_screen_hz: read on the main thread, used from the render thread (front_screen_max_fps)
#include <unistd.h>
#include "front.h"
#include "session_events.h"
#import "front_hdr_apple.h"
#include "hle.h"
#include "dm.h"
#include "haptics_apple.h"
#include "save_sync.h"
#include "DmQuitText.h"
#import <GameController/GameController.h>
#include "account_users.h"
#include "dm_lan_peers.h"
#import "CloudSaves.h"
#import "quit_prompt.h"

void dm_gamepad_active(void);
void dm_gamepad_pads_read(void);
static void quit_close(void);
void dm_gamepad_inactive(void);
#import "DmLayout.h"
#import "DmGameMenu.h"
#import "DmRotation.h"
#include "ios_audio_channels.h"

void front_ios_boot(void);
int front_ios_boot_ok(void);
const char *front_ios_boot_message(void);   // main.m: why a build that keeps the game files off the IPA found none usable (NULL = the generic hint)
const char *front_ios_device_check(void);   // main.m: why this device cannot run the games (its GPU has no BC textures; NULL = supported)
bool front_ios_hud_enabled_from_saved_choice(void);   // main.m: the saved choice enabled Metal's HUD at launch
bool dm_show_launcher(void *view_controller, void (*done)(void));   // Launcher.swift: false = no launcher (no dm/launcher.json, or DM_LAUNCHER=0)
int dm_locate_game_data(void);   // main.m: (re)decide where the game data is; NO when there still is none
void dm_prewarm_upload_schedule(void);

static NSMutableArray<id> *g_session_observers;
static NSTimer *g_fps_timer;
#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
// The image's ordinary data is restored when the shelf returns. Keep the
// generation outside those sections so delayed UIKit callbacks cannot match
// the next session, even if the same framework is selected again.
static dispatch_group_t g_front_saves; // created on main; only read after focus admission closes
static _Atomic uint64_t g_front_epoch __attribute__((section("__DATA,__dm_keep"))) = 1;
static BOOL front_epoch_current(uint64_t epoch) {
    return (epoch & 1) && atomic_load(&g_front_epoch) == epoch;
}
#endif
static void front_queue_main(dispatch_time_t time, dispatch_block_t work) {
#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
    uint64_t epoch = atomic_load(&g_front_epoch);
    dispatch_block_t checked = ^{ if (front_epoch_current(epoch)) work(); };
#else
    dispatch_block_t checked = work;
#endif
    if (time == DISPATCH_TIME_NOW) dispatch_async(dispatch_get_main_queue(), checked);
    else dispatch_after(time, dispatch_get_main_queue(), checked);
}
static void front_watch_notification(NSNotificationName name, void (^work)(NSNotification *)) {
#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
    uint64_t epoch = atomic_load(&g_front_epoch);
    void (^checked)(NSNotification *) = ^(NSNotification *note) { if (front_epoch_current(epoch)) work(note); };
#else
    void (^checked)(NSNotification *) = work;
#endif
    if (!g_session_observers) g_session_observers = [NSMutableArray new];
    id token = [NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:checked];
    [g_session_observers addObject:token];
}

#ifdef DM_CLASSIC_SHELF_LIFECYCLE
void dm_gamepad_classic_close(void);
void dm_haptics_apple_classic_close(void);
void front_ios_classic_request_return(void (^status)(NSString *, BOOL));
#endif
static CAMetalLayer *g_layer;
static void front_ios_notify_setup(void);
static void front_ios_notify_ask(void);
static void front_ios_power_watch(void);
static void screen_refresh(void);
static void front_ios_audio_watch(void);
static void front_ios_audio_mute_changed(void);
static UILabel *front_ios_fps_label(void);

@interface DmGameView : UIView
@property (nonatomic) CGFloat maxPixelWidth;   // 0: the screen's own pixels; a TV caps the drawable at 1920 across (tv_attach)
@end
@implementation DmGameView
+ (Class)layerClass { return CAMetalLayer.class; }
- (instancetype)initWithFrame:(CGRect)f {
    if ((self = [super initWithFrame:f])) {
        if (@available(iOS 17.0, *)) {
            [self registerForTraitChanges:@[UITraitDisplayScale.class] withHandler:^(id<UITraitEnvironment> environment, UITraitCollection *previous) {
                [(UIView *)environment setNeedsLayout];
            }];
        }
        CAMetalLayer *l = (CAMetalLayer *)self.layer;
        l.device = MTLCreateSystemDefaultDevice();
        front_hdr_layer_apply(l, 0);   // the game's sRGB bytes, labelled as such (HDR output, below)
        l.contentsScale = MAX(self.traitCollection.displayScale, 1); l.framebufferOnly = NO; l.opaque = YES;
        self.backgroundColor = UIColor.blackColor;
    }
    return self;
}
- (void)traitCollectionDidChange:(UITraitCollection *)previous {
    [super traitCollectionDidChange:previous];
    if (@available(iOS 17.0, *)) return;
    if (previous && previous.displayScale != self.traitCollection.displayScale) [self setNeedsLayout];
}
- (void)didMoveToWindow { [super didMoveToWindow]; [self setNeedsLayout]; screen_refresh(); }   // the phone's screen or a TV's (DmTVSceneDelegate)
- (void)layoutSubviews {   // render at the pixels of the screen the view is on (an iPad window can move to another), at most maxPixelWidth across
    [super layoutSubviews];
    CAMetalLayer *l = (CAMetalLayer *)self.layer;
    UIScreen *screen = self.window.windowScene.screen;
    CGFloat scale = screen ? screen.nativeScale : MAX(self.traitCollection.displayScale, 1);
    if (self.maxPixelWidth > 0) scale = MIN(scale, self.maxPixelWidth / MAX(self.bounds.size.width, 1));
    l.contentsScale = scale;
    screen_refresh();   // an iPad window moved to another display lays out again (the display scale trait above)
    CGSize px = CGSizeMake(self.bounds.size.width * l.contentsScale, self.bounds.size.height * l.contentsScale);
    if (!CGSizeEqualToSize(l.drawableSize, px)) { l.drawableSize = px; dm_fstep_settle(); }
}
@end
static void tv_attach(void);

@interface DmRootView : UIView
@end
@implementation DmRootView
+ (BOOL)requiresConstraintBasedLayout { return YES; }
- (void)updateConstraints {
#if __has_include(<UIKit/UIHingeInteraction.h>)
    if (@available(iOS 27.1, *)) {
        // Reading here registers UIKit's automatic reserved-region invalidation.
        [self reservedRegionsOfKind:UIViewReservedRegionKind.divisionRegionKind options:UIViewReservedRegionQueryOptionsIncludeInactive];
        [self setNeedsLayout];
    }
#endif
    [super updateConstraints];
}
@end

@interface DmRootVC : UIViewController
@property (nonatomic, strong) DmGameView *game;
@property (nonatomic, strong) UIView *pad;
@property (nonatomic, strong) UILabel *fps;
@property (nonatomic) BOOL launched;
@property (nonatomic, strong) id tv;   // the TV scene accessory's registration (iOS 27)
@property (nonatomic) BOOL customPicture;   // DM_VIEWPORT_CUSTOM: custom landscape viewport (DmLayout.h dm_layout_custom_picture)
@property (nonatomic) CGFloat pictureScale, pictureX, pictureY;
@property (nonatomic) BOOL partiallyOpen;   // an iPhone Duo's hinge half open (UIHingeInteraction, iOS 27.1)
@property (nonatomic) NSInteger hingeStatus;
@property (nonatomic, copy) NSString *layoutLog;   // the last layout line logged
#if __has_include(<UIKit/UIHingeInteraction.h>)
- (void)hingeChanged:(UIHinge *)hinge API_AVAILABLE(ios(27.1));
#endif
@property (nonatomic) BOOL hasLauncher;   // the app has a settings screen: a failed Play goes back to it (its Game data section is the way out)
- (void)startGame;
- (void)showFPS:(BOOL)on;
@end
static DmRootVC *g_root;
static CGFloat picture_number(const char *value, CGFloat fallback) {
    if (!value || !*value) return fallback;
    char *end;
    double n = strtod(value, &end);
    return end != value && !*end && isfinite(n) ? n : fallback;
}
static CGFloat g_picture_aspect = DM_PICTURE_16_9;   // the presented picture's width / height (front_picture_shape); main thread
static void launcher_done(void) { [g_root startGame]; }
@implementation DmRootVC
- (void)loadView { self.view = [DmRootView new]; }
- (void)showHint:(NSString *)text {   // why the game cannot start, centered over the black screen
    UILabel *lb = [[UILabel alloc] initWithFrame:CGRectInset(self.view.bounds, 40, 40)];
    lb.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    lb.numberOfLines = 0; lb.textAlignment = NSTextAlignmentCenter; lb.textColor = UIColor.whiteColor;
    lb.text = text; [self.view addSubview:lb];
}
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
#if __has_include(<UIKit/UIHingeInteraction.h>)
    if (@available(iOS 27.1, *)) {
        __weak DmRootVC *weakSelf = self;
        [self.view addInteraction:[[UIHingeInteraction alloc] initWithUpdateHandler:^(UIHingeInteraction *interaction, UIHingeInteractionUpdate *update) {
            [weakSelf hingeChanged:update.hinge];
        }]];
    }
#endif
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
    if (!(atomic_load(&g_front_epoch) & 1)) atomic_fetch_add(&g_front_epoch, 1);
#endif
    front_ios_power_watch();
    front_ios_notify_setup();
    if (!front_ios_boot_ok()) {   // No game files: show a hint and do not start the host
        const char *why = front_ios_boot_message();
        [self showHint:why ? [NSString stringWithFormat:@"Game files unusable.\n%s", why] : @"Game files not found.\nPut the RomFS folder into this App's Documents as \"romfs\" (Files app), then restart."]; return;
    }
    front_ios_audio_watch();
#if defined(__IPHONE_27_0)   // compiled only with an SDK that has the scene accessory API
    if (@available(iOS 27.0, *)) {   // iOS 27 offers a TV scene only to a registered scene accessory, no longer from the Info.plist entry alone (that path stays for iOS 26)
        UISceneConfiguration *c = [[UISceneConfiguration alloc] initWithName:@"TV" sessionRole:UIWindowSceneSessionRoleExternalDisplayNonInteractive];
        c.delegateClass = NSClassFromString(@"DmTVSceneDelegate");
        self.tv = [self registerSceneAccessory:[UISceneAccessory externalNonInteractiveSceneAccessoryWithConfiguration:c]];
    }
#endif
}
#if __has_include(<UIKit/UIHingeInteraction.h>)
- (void)hingeChanged:(UIHinge *)hinge API_AVAILABLE(ios(27.1)) {
    NSInteger status = hinge ? hinge.status : UIHingeStatusUnknown;
    if (self.hingeStatus != status) {
        self.hingeStatus = status;
        LOG("front end: Duo hinge status %ld, angle %.3f", (long)status, hinge.angle);
    }
    self.partiallyOpen = status == UIHingeStatusPartiallyOpen;
    [self.view setNeedsUpdateConstraints];
    [self.view setNeedsLayout];
}
#endif
// The game view, the pad and the frame-rate counter are made once the launcher has set the switches they read (DM_SHOW_FPS, DM_METAL_HUD); the host's loading began at app launch (main.m)
- (void)startGame {
    if (self.game) return;
    if (!dm_locate_game_data()) {   // no game data (nothing picked, nothing in Documents): the game cannot start
        if (self.hasLauncher) { dm_show_launcher((__bridge void *)self, launcher_done); return; }   // back to the settings screen, whose Game data section picks a location
        UILabel *lb = [[UILabel alloc] initWithFrame:CGRectInset(self.view.bounds, 40, 40)];
        lb.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        lb.numberOfLines = 0; lb.textAlignment = NSTextAlignmentCenter; lb.textColor = UIColor.whiteColor;
        lb.text = @"Game files not found.\nPut the RomFS folder into this App's Documents as \"romfs\" (Files app), then restart.";
        [self.view addSubview:lb]; return;
    }
    const char *net = getenv("DM_NETWORK");
    if (net && !strcmp(net, "lan")) {
        dm_lan_apply_saved_peers();
        dm_lan_discovery_start();   // A prompt still on screen does not hold the game or clear the player's choice.
    }
    dm_cloud_saves_env();   // DM_SAVE_SYNC from the launcher's Cloud saves pick, before the game's first save mount reads it (CloudSaves.m, save_sync.h)
    if (!getenv("DM_USER")) {   // saved account.user applies on DM_LAUNCHER=0 / multi-program launches too
        NSString *saved = [NSUserDefaults.standardUserDefaults stringForKey:@"account.user"];
        unsigned mask = dm_account_users_reload();
        int slot = saved ? dm_account_parse_user_env(saved.UTF8String) : -1;
        if (slot > 0 && (mask & (1u << slot))) {
            char num[4]; snprintf(num, sizeof num, "%d", slot + 1);
            setenv("DM_USER", num, 0);
        }
    }
    front_hud_env();   // apply the Play selection before the device check and game view (GitHub issue #840)
    const char *dev = front_ios_device_check();
    if (dev) { dm_session_events_end_boot_failed(); [self showHint:[NSString stringWithFormat:@"This device is not supported.\n%s", dev]]; return; }   // the host does not start
    dm_rotation_set(NULL);   // the launcher's pick (Play put it in the environment), a saved one with DM_LAUNCHER=0, or an env file's
    const char *custom = getenv("DM_VIEWPORT_CUSTOM");
    self.customPicture = custom && atoi(custom) != 0;
    self.pictureScale = picture_number(getenv("DM_VIEWPORT_SCALE"), 1);
    self.pictureX = picture_number(getenv("DM_VIEWPORT_X"), 0);
    self.pictureY = picture_number(getenv("DM_VIEWPORT_Y"), 0);
    if (@available(iOS 17.0, *)) {
        self.view.window.traitOverrides.preferredContentSizeCategory = UIContentSizeCategorySmall;   // UIKit draws the in-game menu (GameMenu.swift) in this window: it keeps one compact text size over the game, whatever the system's text size
    }
    self.game = [[DmGameView alloc] initWithFrame:self.view.bounds];
    dm_prewarm_upload_schedule();
    [self.view addSubview:self.game];
    g_layer = (CAMetalLayer *)self.game.layer;
    if (getenv("DM_METAL_HUD") && atoi(getenv("DM_METAL_HUD"))) { g_layer.developerHUDProperties = @{@"mode": @"default"}; LOG("front end: Metal performance HUD on (DM_METAL_HUD)"); }   // Apple's HUD over the game: frame rate, frame and GPU time, memory
    else if (front_ios_hud_enabled_from_saved_choice()) g_layer.developerHUDProperties = @{@"mode": @"disabled"};   // the launcher switched off a HUD enabled by the saved choice
    dm_haptics_apple_init();
    self.pad = dm_gamepad_view(self.view.bounds);
    self.pad.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:self.pad];
    const char *fps = getenv("DM_SHOW_FPS");
    [self showFPS:fps ? atoi(fps) != 0 : [[NSBundle.mainBundle objectForInfoDictionaryKey:@"DMShowFPS"] boolValue]];
    [self.view setNeedsLayout]; [self.view layoutIfNeeded];
    UIApplication.sharedApplication.idleTimerDisabled = YES;
    tv_attach();   // a TV connected while the launcher showed
    const char *mute = getenv("DM_AUDIO_MUTE");
    if (mute) dm_audio_mute_set(atoi(mute) != 0);
    front_ios_boot();
}
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    CGRect b = self.view.bounds; if (!self.game) return;
    CGRect division = CGRectNull;   // an iPhone Duo's fold, as UIKit reports it (iOS 27.1)
    NSMutableArray<NSString *> *regionLog = [NSMutableArray array];
#if __has_include(<UIKit/UIHingeInteraction.h>)
    if (@available(iOS 27.1, *)) {
        for (UIViewReservedRegion *region in [self.view reservedRegionsOfKind:UIViewReservedRegionKind.divisionRegionKind options:UIViewReservedRegionQueryOptionsIncludeInactive]) {
            [regionLog addObject:[NSString stringWithFormat:@"%@ active=%d", NSStringFromCGRect(region.frame), region.isActive]];
            CGRect candidate = dm_horizontal_division(b, region.frame);
            if (CGRectIsNull(division) && !CGRectIsNull(candidate)) division = candidate;
        }
    }
#endif
    BOOL duoPortrait = b.size.height > b.size.width && (self.hingeStatus != 0 || !CGRectIsNull(division));
    UIEdgeInsets gameInsets = dm_game_safe_insets(b, self.view.safeAreaInsets, duoPortrait);
    BOOL onTV = self.game.superview != self.view;   // the TV's view lays the picture out; the phone is all pad
    DmLayout layout = onTV ? dm_layout_pad_only(b) : dm_layout(b, gameInsets, self.partiallyOpen, division, g_picture_aspect);
    if (!onTV && self.customPicture)
        layout = dm_layout_custom_picture(layout, b, self.pictureScale, self.pictureX, self.pictureY);
    if (!onTV) self.game.frame = layout.game;
    layout.topSafeOnly = duoPortrait;
    NSString *line = [NSString stringWithFormat:@"%@, hinge %ld%s, divisions %@, picture %@, controls %@", onTV ? @"pad only (picture on the TV)" : layout.separated ? @"split" : layout.customPicture ? @"overlay, Custom" : @"overlay",
                      (long)self.hingeStatus, self.partiallyOpen ? " (half open)" : "", regionLog, NSStringFromCGRect(layout.game), NSStringFromCGRect(layout.controls)];
    if (![line isEqualToString:self.layoutLog]) { self.layoutLog = line; LOG("front end: layout %s", line.UTF8String); }
    self.pad.frame = b;
    dm_gamepad_arrange(self.pad, layout);
    if (self.fps) {   // the top row's free stretch: right of DmGamepad.m's L3 key (102 + 17 of its units from the safe edge), level with − / + (22 units down); u is its unit
        CGRect s = CGRectIntersection(layout.controls, UIEdgeInsetsInsetRect(b, gameInsets));
        CGFloat u = layout.separated ? MIN(MIN(s.size.height / 430.0, s.size.width / 700.0), 1.3) : MIN(b.size.height / 430.0, 1.3);
        CGFloat width = MIN(MAX(64, ceil(self.fps.intrinsicContentSize.width) + 12), MAX(64, s.size.width/2 - 180*u));
        self.fps.frame = CGRectMake(floor(CGRectGetMinX(s) + 130 * u), floor(CGRectGetMinY(s) + 22 * u - 11), width, 22);
    }
}
- (void)showFPS:(BOOL)on {   // the frame-rate counter: DM_SHOW_FPS at Play, then the in-game menu
    if (on && !self.fps) { self.fps = front_ios_fps_label(); [self.view addSubview:self.fps]; [self.view setNeedsLayout]; }   // above the pad, which hides while a controller is connected
    self.fps.hidden = !on;
}
- (void)viewDidAppear:(BOOL)a {
    [super viewDidAppear:a];
    if (!front_ios_boot_ok() && front_ios_boot_message() && !self.presentedViewController) {   // a slim build whose game file image is missing or another version (main.m)
        UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Game files" message:@(front_ios_boot_message()) preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:a animated:YES completion:nil];
    }
    if (self.launched || !front_ios_boot_ok()) return;
    self.launched = YES; g_root = self;
    self.hasLauncher = dm_show_launcher((__bridge void *)self, launcher_done);
    if (!self.hasLauncher) [self startGame];   // the settings screen first (Launcher.swift), when the app has one
    front_ios_notify_ask();
}
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }   // Edge gestures need two swipes, to avoid accidental exits
- (BOOL)prefersStatusBarHidden { return YES; }
- (UIInterfaceOrientationMask)supportedInterfaceOrientations { return dm_rotation_vc_mask(); }
@end
UIViewController *front_ios_root(void) { return [DmRootVC new]; }

// Rotation (DM_ROTATION; DmRotation.h, DmLayout.h dm_rotation_mask). The phone's Info.plist lists only the two landscapes (the Duo's inner display follows its bounds) and the iPad's
// all four; the app delegate (main.m) answers with this, which replaces that list, so portrait can be chosen on a phone too while auto keeps each device's list
#include "DmAppRotation.inc"

// A TV (cable or AirPlay): iOS gives the app the TV as a scene of its own instead of mirroring the phone. The game's view moves there, 16:9 fills the TV, and the game is
// docked as a Switch on its dock (1080p, the operation mode change notification); the phone keeps the pad. Unplugging puts the view back and the mode the game had before
@interface DmTVVC : UIViewController
@end
@implementation DmTVVC
- (void)viewDidLoad { [super viewDidLoad]; self.view.backgroundColor = UIColor.blackColor; }
- (void)viewDidLayoutSubviews { [super viewDidLayoutSubviews]; for (UIView *v in self.view.subviews) v.frame = dm_aspect_fit(self.view.bounds, g_picture_aspect); }
@end
static UIWindow *g_tv; static int g_tv_mode_was = -1;
static void tv_attach(void) {
    DmGameView *v = g_root.game; if (!g_tv || !v || v.superview == g_tv.rootViewController.view) return;
    // at most 1080p: the game renders 1080p docked, and a 4K drawable only adds an upscale and a 4K stream (an AirPlay TV showed black, the GPU went from 15 to 60 ms a frame).
    // Taken from the picture, not the screen, so a display of another shape still gets the full 1920 pixels across the picture (DmGameView layoutSubviews applies it)
    v.maxPixelWidth = 1920;
    [g_tv.rootViewController.view addSubview:v]; [g_tv.rootViewController.view setNeedsLayout]; [g_root.view setNeedsLayout];   // the phone's pad takes the whole screen
    CGRect f = dm_aspect_fit(g_tv.bounds, g_picture_aspect); CGFloat scale = MIN(g_tv.windowScene.screen.nativeScale, 1920.0 / MAX(f.size.width, 1));
    if (g_tv_mode_was < 0) g_tv_mode_was = dm_opmode();
    dm_set_opmode(1); dm_gamepad_opmode_changed();
    LOG("front end: TV connected (%.0fx%.0f points), the picture moves there at %.0fx%.0f, console mode", g_tv.bounds.size.width, g_tv.bounds.size.height, f.size.width * scale, f.size.height * scale);
}
static void tv_detach(void) {
    DmGameView *v = g_root.game; g_tv = nil; v.maxPixelWidth = 0;
    if (v && v.superview != g_root.view) { [g_root.view insertSubview:v atIndex:0]; [g_root.view setNeedsLayout]; }
    if (g_tv_mode_was >= 0) { dm_set_opmode(g_tv_mode_was); g_tv_mode_was = -1; dm_gamepad_opmode_changed(); }
    LOG("front end: TV disconnected, the picture is back on the phone");
}
void front_picture_shape(int w, int h) {   // front.h: the views take the presented picture's shape (a sized vi::CreateLayer's) instead of 16:9
    if (w <= 0 || h <= 0) return;
    CGFloat a = (CGFloat)w / h;
    front_queue_main(DISPATCH_TIME_NOW, ^{
        if (a == g_picture_aspect) return;
        g_picture_aspect = a; LOG("front end: picture shape %dx%d, the game's view follows it", w, h);
        [g_root.view setNeedsLayout]; if (g_tv) [g_tv.rootViewController.view setNeedsLayout];
    });
}

// The settings the in-game menu offers (GameMenu.swift, from the gamepad's menu button), each taking effect while the game runs; the launcher's other settings need the next start.
// value NULL: only whether env is one of them; otherwise apply it (GameMenu.swift has saved it and put it in the environment). Console mode changes as on a Switch put in or taken out of its
// dock (the operation mode change notification); while a TV shows the picture the game stays docked, and the choice applies when the TV is unplugged
__attribute__((weak)) void mtl_set_present_upscale(int on) { (void)on; }
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
void mtl_set_framegen(int on);
#else
__attribute__((weak)) void mtl_set_framegen(int on) { (void)on; }
#endif
bool dm_setting_live(const char *env, const char *value) {
    if (!env || !g_root.game) return false;
    if (!strcmp(env, "DM_VIEWPORT_CUSTOM")) {
        if (value) { g_root.customPicture = atoi(value) != 0; [g_root.view setNeedsLayout]; }
        return true;
    }
    if (!strcmp(env, "DM_VIEWPORT_SCALE")) {
        if (value) { g_root.pictureScale = picture_number(value, 1); [g_root.view setNeedsLayout]; }
        return true;
    }
    if (!strcmp(env, "DM_VIEWPORT_X")) {
        if (value) { g_root.pictureX = picture_number(value, 0); [g_root.view setNeedsLayout]; }
        return true;
    }
    if (!strcmp(env, "DM_VIEWPORT_Y")) {
        if (value) { g_root.pictureY = picture_number(value, 0); [g_root.view setNeedsLayout]; }
        return true;
    }
    if (!strcmp(env, "DM_OPMODE")) {
        if (!value) return true;
        int m = atoi(value) ? 1 : 0;
        if (g_tv_mode_was >= 0) { g_tv_mode_was = m; LOG("front end: console mode %s once the TV is unplugged (in-game menu)", m ? "docked" : "handheld"); return true; }
        dm_set_opmode(m); dm_gamepad_opmode_changed(); LOG("front end: console mode %s (in-game menu)", m ? "docked" : "handheld");
        return true;
    }
    if (!strcmp(env, "DM_ROTATION")) { if (value) dm_rotation_set(value); return true; }
    if (!strcmp(env, "DM_SHOW_FPS")) { if (value) [g_root showFPS:atoi(value) != 0]; return true; }
    if (!strcmp(env, "DM_METAL_HUD")) {
        if (value && g_layer) {
            int on = atoi(value) != 0;
            g_layer.developerHUDProperties = @{@"mode": on ? @"default" : @"disabled"};
            LOG("front end: Metal performance HUD %s (in-game menu)", on ? "on" : "off");
        }
        return true;
    }
    if (!strcmp(env, "DM_PRESENT_UPSCALE") || !strcmp(env, "DM_UPSCALER")) {
        if (value) {
            int on = !strcmp(value, "metalfx") || atoi(value) > 0;
            mtl_set_present_upscale(on);
        }
        return true;
    }
    if (!strcmp(env, "DM_FRAMEGEN")) {
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
        int mtl_framegen_supported(void);
        if (!mtl_framegen_supported()) return false;
        if (value) mtl_set_framegen(atoi(value) > 0 || !strcmp(value, "opticalflow"));
        return true;
#elif defined(DM_RETAINED_CURRENT_HOST) && !defined(DM_OOT_LEGACY_RENDERER)
        // This classic renderer has a spatial scaler but no interpolation pass.
        return false;
#else
        if (value) mtl_set_framegen(atoi(value) > 0 || !strcmp(value, "opticalflow"));
        return true;
#endif
    }
    if (!strcmp(env, "DM_TOUCH_HAPTICS")) { if (value) dm_gamepad_touch_feedback(atoi(value) != 0); return true; }
    if (!strcmp(env, "DM_RUMBLE")) { if (value) { dm_haptics_set_enabled(atoi(value) != 0); LOG("front end: game rumble %s (in-game menu)", atoi(value) ? "on" : "off"); } return true; }
    if (!strcmp(env, "DM_AUDIO_MUTE")) {
        if (value) {
            int m = atoi(value) != 0;
            dm_audio_mute_set(m);
            LOG("front end: sound %s (in-game menu)", m ? "muted" : "unmuted");
            front_ios_audio_mute_changed();
        }
        return true;
    }
    return false;
}
@interface DmTVSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow *window;
@end
@implementation DmTVSceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)o {
    UIWindowScene *ws = (UIWindowScene *)scene;
    ws.screen.overscanCompensation = UIScreenOverscanCompensationNone;   // fill 16:9 HDMI monitors/TVs edge-to-edge instead of UIKit's default overscan downscale
    self.window = [[UIWindow alloc] initWithWindowScene:ws];
    self.window.rootViewController = [DmTVVC new];
    self.window.hidden = NO;   // without a window iOS goes on mirroring the phone; not key, so the phone's window keeps the keyboard
    g_tv = self.window; tv_attach();
}
- (void)sceneDidDisconnect:(UIScene *)s { if (g_tv == self.window) tv_detach(); self.window = nil; }
@end

// Thermal state and screen brightness for the power and present rows every 300 frames (hle_nvn.c; its weak defaults return -1 on the Mac). thermalState: 0 nominal, 1 fair, 2 serious, 3 critical.
// Brightness is read on the main thread at start and on each change; every change of the thermal state and of Low Power Mode (which lowers the CPU clock) is logged with the time since launch
static _Atomic double g_brightness = -1;
int dm_thermal_now(void) { return (int)NSProcessInfo.processInfo.thermalState; }
int dm_low_power_now(void) { return NSProcessInfo.processInfo.lowPowerModeEnabled; }   // the frame step does not probe in it (hle_nvn.c fstep_cpu_slowed)
double dm_brightness_now(void) { return g_brightness; }
static void front_ios_power_watch(void) {
    g_brightness = UIScreen.mainScreen.brightness;
    front_watch_notification(UIScreenBrightnessDidChangeNotification, ^(NSNotification *n) { (void)n; g_brightness = UIScreen.mainScreen.brightness; });
    front_watch_notification(NSProcessInfoThermalStateDidChangeNotification, ^(NSNotification *n) {
        (void)n; LOG("front end: thermal state → %d (%.0f s after launch)", dm_thermal_now(), (now_ns() - g_t0_ns) / 1e9); });
    front_watch_notification(NSProcessInfoPowerStateDidChangeNotification, ^(NSNotification *n) {
        (void)n; LOG("front end: Low Power Mode → %s (%.0f s after launch)", dm_low_power_now() ? "on" : "off", (now_ns() - g_t0_ns) / 1e9); screen_refresh(); });
    front_watch_notification(UIScreenModeDidChangeNotification, ^(NSNotification *n) { (void)n; screen_refresh(); });
    screen_refresh();
    LOG("front end: thermal state %d, brightness %.2f, Low Power Mode %s, screen %d Hz", dm_thermal_now(), g_brightness, dm_low_power_now() ? "on" : "off", front_screen_max_fps());
}

// Frame-rate counter: the frames put on screen in the last second (nvn_mtl.m counts them for NVN and for the Vulkan layer alike; frames the display link merged away are not counted).
// On when the IPA was built with it (the NSP script's SHOW_FPS / --show-fps → DMShowFPS in Info.plist); DM_SHOW_FPS=0 / 1 (the launcher, Documents/env.txt) overrides that without a rebuild,
// and the in-game menu turns it on and off ([DmRootVC showFPS:])
uint64_t mtl_present_count(void);
static UILabel *front_ios_fps_label(void) {
    UILabel *l = [UILabel new];
    l.font = [UIFont monospacedDigitSystemFontOfSize:13 weight:UIFontWeightSemibold]; l.textColor = UIColor.whiteColor; l.textAlignment = NSTextAlignmentCenter;
    l.backgroundColor = [UIColor colorWithWhite:0 alpha:0.45]; l.layer.cornerRadius = 6; l.layer.masksToBounds = YES; l.userInteractionEnabled = NO;
    l.text = @"-- fps";
    l.adjustsFontSizeToFitWidth = YES;
    l.minimumScaleFactor = 0.65;
    __block double t0 = CACurrentMediaTime();
#if defined(DM_OOT_LEGACY_RENDERER) || defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
    void mtl_framegen_counts(uint64_t *, uint64_t *, uint64_t *);
    __block uint64_t n0, shown0;
    uint64_t real;
    mtl_framegen_counts(&n0, &shown0, &real);
    BOOL chinese = [dm_quit_language(dm_quit_current_language()) hasPrefix:@"zh"];
#else
    __block uint64_t n0 = mtl_present_count();
#endif
    g_fps_timer = [NSTimer scheduledTimerWithTimeInterval:1.0 repeats:YES block:^(NSTimer *t) {
        (void)t;
        double now = CACurrentMediaTime(), dt = now - t0;
#if defined(DM_OOT_LEGACY_RENDERER) || defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
        uint64_t n, shown, realNow;
        mtl_framegen_counts(&n, &shown, &realNow);
        int mtl_get_framegen(void);
        if (dt > 0 && dt < 1.5) {
            if (mtl_get_framegen())
                l.text = [NSString stringWithFormat:chinese ? @"\u6E38\u620F %.0f \u00B7 \u663E\u793A %.0f" : @"Game %.0f \u00B7 Display %.0f", (n-n0)/dt, (shown-shown0)/dt];
            else l.text = [NSString stringWithFormat:@"%.0f fps", (n-n0)/dt];
            [l.superview setNeedsLayout];
        }
        shown0 = shown;
#else
        uint64_t n = mtl_present_count();
        if (dt > 0 && dt < 1.5) l.text = [NSString stringWithFormat:@"%.0f fps", (n - n0) / dt];
#endif
        n0 = n; t0 = now;
    }];
    LOG("front end: frame-rate counter on");
    return l;
}

// Progress screen of the prepare step (front.h front_progress): a dark view over the game's view and the pad, the title, a bar and a count, centered; UIKit views, so it draws while the game's thread waits
static UIView *g_prog; static UILabel *g_prog_count; static UIProgressView *g_prog_bar; static UILabel *g_prog_title;
void (*front_progress_hook)(const char *title, long done, long total);
void front_progress(const char *title, long done, long total) {
    if (!g_layer) return;
    NSString *tt = title ? @(title) : nil;
    void (*hook)(const char *, long, long) = front_progress_hook;
    if (hook) { front_queue_main(DISPATCH_TIME_NOW, ^{ hook(tt.UTF8String, done, total); }); return; }   // the host app draws it (front.h)
    front_queue_main(DISPATCH_TIME_NOW, ^{
        if (!tt) { [g_prog removeFromSuperview]; g_prog = nil; return; }
        if (!g_prog) {
            UIView *root = g_root.view; if (!root) return;
            g_prog = [[UIView alloc] initWithFrame:root.bounds]; g_prog.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
            g_prog.backgroundColor = [UIColor colorWithWhite:0.06 alpha:0.94];
            UIView *box = [[UIView alloc] initWithFrame:CGRectMake(floor((root.bounds.size.width - 320) / 2), floor((root.bounds.size.height - 96) / 2), 320, 96)];
            box.autoresizingMask = UIViewAutoresizingFlexibleLeftMargin | UIViewAutoresizingFlexibleRightMargin | UIViewAutoresizingFlexibleTopMargin | UIViewAutoresizingFlexibleBottomMargin;
            g_prog_title = [[UILabel alloc] initWithFrame:CGRectMake(0, 4, 320, 30)]; g_prog_title.textAlignment = NSTextAlignmentCenter; g_prog_title.textColor = UIColor.whiteColor;
            g_prog_title.font = [UIFont systemFontOfSize:20 weight:UIFontWeightSemibold];
            g_prog_bar = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault]; g_prog_bar.frame = CGRectMake(20, 48, 280, 4);
            g_prog_count = [[UILabel alloc] initWithFrame:CGRectMake(0, 64, 320, 22)]; g_prog_count.textAlignment = NSTextAlignmentCenter;
            g_prog_count.textColor = [UIColor colorWithWhite:0.72 alpha:1]; g_prog_count.font = [UIFont monospacedDigitSystemFontOfSize:13 weight:UIFontWeightRegular];
            [box addSubview:g_prog_title]; [box addSubview:g_prog_bar]; [box addSubview:g_prog_count]; [g_prog addSubview:box];
            [root addSubview:g_prog];
        }
        g_prog_title.text = tt; g_prog_bar.progress = total > 0 ? (float)done / (float)total : 0;
        g_prog_count.text = [NSString stringWithFormat:@"%@ of %@", [NSNumberFormatter localizedStringFromNumber:@(done) numberStyle:NSNumberFormatterDecimalStyle],
                             [NSNumberFormatter localizedStringFromNumber:@(total) numberStyle:NSNumberFormatterDecimalStyle]];
    });
}
void *front_metal_layer(void) { return (__bridge void *)g_layer; }
int front_display_pixels(int *w, int *h) {   // the screen in pixels, landscape (nativeBounds is portrait); UIScreen's sizes may be read from any thread
    CGRect b = UIScreen.mainScreen.nativeBounds; int a = (int)b.size.width, c = (int)b.size.height;
    if (a <= 0 || c <= 0) return 0;
    *w = a > c ? a : c; *h = a > c ? c : a; return 1;
}
// The highest frame rate of the screen the game is shown on (front.h), which the 120 fps path needs at 120: hle_nvn.c high_cap_tick caps at 60 on a screen below 120 Hz,
// and the display link follows it (nvn_mtl.m link_range, link_sync). Read on the main thread, as the Mac front end does (front_mac.m screen_refresh), whenever it can change:
// at launch, when the game view moves to a window (the phone's, or a TV's: its own rate, as the picture is there) or lays out (an iPad window moved to another display),
// when the screen's mode changes and when Low Power Mode is turned on or off. Low Power Mode holds a ProMotion screen at 60 Hz, so the rate is 60 then, whatever
// maximumFramesPerSecond says. Before the game view has a window: the app's own scene (UIScreen.mainScreen is deprecated in iOS 26). 0 until read
static _Atomic int g_screen_hz;
int front_screen_max_fps(void) { return atomic_load_explicit(&g_screen_hz, memory_order_relaxed); }
static void hdr_screen_for(UIScreen *s);
static void screen_refresh(void) {
    UIWindowScene *ws = (g_root.game ?: g_root.view).window.windowScene;
    if (!ws) for (UIScene *s in UIApplication.sharedApplication.connectedScenes)
        if ([s isKindOfClass:UIWindowScene.class] && [s.session.role isEqualToString:UIWindowSceneSessionRoleApplication]) { ws = (UIWindowScene *)s; break; }
    if (ws) hdr_screen_for(ws.screen);
    int hz = ws ? (int)ws.screen.maximumFramesPerSecond : 0, lpm = dm_low_power_now();
    if (hz <= 0) return;   // no screen yet: keep what was read
    if (lpm && hz > 60) hz = 60;
    int was = atomic_exchange_explicit(&g_screen_hz, hz, memory_order_relaxed);
    if (was && was != hz) LOG("front end: screen %d Hz → %d Hz%s", was, hz, lpm ? " (Low Power Mode)" : "");
}
// HDR output (front.h front_layer_hdr, front_edr_poll; nvn_mtl.m, HDR output). The layer the present asks for, applied on the main thread: as in front_mac.m, each layer labelled with the
// colours its values are in, never left to the system's default: SDR is BGRA8Unorm in kCGColorSpaceSRGB (DmGameView sets it); HDR is RGBA16Float with extended range content and
// no EDR metadata in kCGColorSpaceExtendedLinearSRGB, for both HDR routes (the present writes linear BT.709 values for a PQ window too, and its colours outside BT.709 as negative
// values); leaving HDR sets kCGColorSpaceSRGB again, never NULL. The headroom of the screen the game view is on (the phone's, or a TV's) goes to the present on screen refresh (including before boot,
// so a game querying HDR once at startup sees EDR) and every 32 presents while HDR is on: UIScreen's potentialEDRHeadroom and currentEDRHeadroom (iOS 16), which UIKit reads on the main thread and posts no notification for
void mtl_present_edr(float potential, float live);   // nvn_mtl.h
static _Atomic int g_hdr_want;   // the mode the present asked for (front.h): 0 SDR, 1 HDR
static int g_hdr_mode;   // main thread: the mode the layer has
static void hdr_screen_for(UIScreen *s) {   // main thread: the screen's headroom to the present
    if (s) mtl_present_edr((float)s.potentialEDRHeadroom, (float)s.currentEDRHeadroom);
}
static void hdr_screen(void) { hdr_screen_for((g_root.game ?: g_root.view).window.windowScene.screen); }
void front_layer_hdr(int mode) {
    if (atomic_exchange(&g_hdr_want, mode) == mode) return;
    front_queue_main(DISPATCH_TIME_NOW, ^{
        int m = g_hdr_want;
        if (m == g_hdr_mode || !g_layer) return;
        g_hdr_mode = m;
        front_hdr_layer_apply(g_layer, m);
        char b[96];
        LOG("front end: %s, in %s", m ? "HDR layer (RGBA16Float, extended linear)" : "SDR layer (BGRA8Unorm)", front_hdr_space_name(g_layer.colorspace, b, sizeof b));
        hdr_screen();
    });
}
void front_edr_poll(void) {
    static _Atomic int pending; if (atomic_exchange(&pending, 1)) return;
    front_queue_main(DISPATCH_TIME_NOW, ^{ atomic_store(&pending, 0); hdr_screen(); });
}
// Offline HTML pages (web_apple.m): the page's view goes over the game view and under the gamepad, which lets touches on no control through to it while the page is
// shown (DmGamepad.m hitTest); the page takes them as a click on what they land on, and the gamepad and controllers drive it as on the Switch
void front_web_attach(UIView *box) {
    UIView *v = g_root.view; box.frame = v.bounds;
    if (g_root.game) [v insertSubview:box aboveSubview:g_root.game]; else [v addSubview:box];
}
void front_web_detach(UIView *box) { (void)box; }
// An app of several programs (main.m: dm/programs.txt; DM_EXEC_OUT is set only there). iOS cannot start the app's process again, so oe::ExecuteProgram records the next program and the
// app ends (hle_oe.c); the next start runs it. To spare the player a silent quit, the app names the program on screen for 1.5 s, then schedules a local notification 1 s ahead that
// opens the app again ("Tap to start …"), then ends. Notifications are asked for at the first start of such an app; a player who refuses is asked on screen to open the app again.
// An app of one program that asks to start again (oe::RequestToRelaunchApplication: Super Smash Bros. Ultimate after a language change) cannot either: it asks the player on screen to
// open it again, for 3 s, then ends. No notification there: such an app never asked for them, and a prompt now would come as the app ends
static int multi_program(void) { const char *e = getenv("DM_EXEC_OUT"); return e && *e; }
@interface DmNotifyDelegate : NSObject <UNUserNotificationCenterDelegate>
@end
@implementation DmNotifyDelegate
// The notification can come due before the graceful exit has ended the process: show it anyway, so it waits in the notification centre once the app is gone
- (void)userNotificationCenter:(UNUserNotificationCenter *)c willPresentNotification:(UNNotification *)n withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done {
    (void)c; (void)n; done(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
}
@end
static DmNotifyDelegate *g_notify_delegate;
static void front_ios_notify_setup(void) {   // at each start: the delegate, and no notification left from an earlier hand-off (the app is open now)
    if (!multi_program()) return;
    UNUserNotificationCenter *c = UNUserNotificationCenter.currentNotificationCenter;
    g_notify_delegate = [DmNotifyDelegate new]; c.delegate = g_notify_delegate;
    [c removeAllPendingNotificationRequests]; [c removeAllDeliveredNotifications];
}
static void front_ios_notify_ask(void) {   // iOS asks the player only while the choice is not made, so this shows a prompt at the first start alone
    if (!multi_program()) return;
    [UNUserNotificationCenter.currentNotificationCenter requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound completionHandler:^(BOOL granted, NSError *e) {
        LOG("front end: notifications %s%s%s", granted ? "allowed" : "not allowed", e ? ": " : "", e ? e.localizedDescription.UTF8String : ""); }];
}
static int notify_allowed(void) {
    __block UNAuthorizationStatus st = UNAuthorizationStatusNotDetermined; dispatch_semaphore_t got = dispatch_semaphore_create(0);
    [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *t) { st = t.authorizationStatus; dispatch_semaphore_signal(got); }];
    if (dispatch_semaphore_wait(got, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC))) return 0;
    return st == UNAuthorizationStatusAuthorized || st == UNAuthorizationStatusProvisional || st == UNAuthorizationStatusEphemeral;
}
static void handoff_notice(NSString *text) {   // the game is ending: no sound, and a line on a dark screen in its place
    dm_audio_suspend(1);
    front_queue_main(DISPATCH_TIME_NOW, ^{
        UIWindow *w = g_root.view.window; if (!w) return;
        UIView *o = [[UIView alloc] initWithFrame:w.bounds]; o.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        o.backgroundColor = [UIColor colorWithWhite:0 alpha:0.85];
        UILabel *lb = [[UILabel alloc] initWithFrame:CGRectInset(o.bounds, 40, 0)]; lb.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        lb.numberOfLines = 0; lb.textAlignment = NSTextAlignmentCenter; lb.textColor = UIColor.whiteColor;
        lb.font = [UIFont systemFontOfSize:22 weight:UIFontWeightSemibold]; lb.text = text;
        [o addSubview:lb]; [w addSubview:o];
    });
}
void front_program_handoff(int index, const char *name) {   // front.h; on the guest thread that called oe::ExecuteProgram or oe::RequestToRelaunchApplication, before the graceful exit
    if (!multi_program()) {
        handoff_notice(@"The game restarts.\nOpen the app again to continue.");
        LOG("front end: the app ends to start again; the player is asked to open it again");
        usleep(3000 * 1000); return;
    }
    NSString *nm = name && *name ? @(name) : [NSString stringWithFormat:@"program %d", index];
    if (!notify_allowed()) {
        handoff_notice([NSString stringWithFormat:@"Open the app again to start %@.", nm]);
        LOG("front end: program %d starts at the next start of the app (notifications not allowed)", index);
        usleep(3000 * 1000); return;
    }
    handoff_notice([NSString stringWithFormat:@"Starting %@\u2026", nm]);
    usleep(1500 * 1000);
    UNMutableNotificationContent *c = [UNMutableNotificationContent new]; c.body = [NSString stringWithFormat:@"Tap to start %@", nm];
    UNNotificationRequest *r = [UNNotificationRequest requestWithIdentifier:@"dm.program" content:c trigger:[UNTimeIntervalNotificationTrigger triggerWithTimeInterval:1.0 repeats:NO]];
    __block NSError *err = nil; dispatch_semaphore_t added = dispatch_semaphore_create(0);
    [UNUserNotificationCenter.currentNotificationCenter addNotificationRequest:r withCompletionHandler:^(NSError *e) { err = e; dispatch_semaphore_signal(added); }];
    if (dispatch_semaphore_wait(added, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC))) LOG("[RED] front end: the notification for program %d was not scheduled within 2 s", index);
    else if (err) LOG("[RED] front end: the notification for program %d could not be scheduled: %s", index, err.localizedDescription.UTF8String);
    else LOG("front end: \"Starting %s\" shown, notification for program %d scheduled", nm.UTF8String, index);
}
void front_run(void (*guest)(void)) { guest(); }   // Already on main.m's big-stack thread

#include "DmUserSelect.inc"

// Software keyboard: show a UIAlertController on the main thread, the calling thread waits for the result
int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap) {
    (void)max_chars;
    if (!g_layer) return -1;
    __block int r = 0; __block NSString *text = nil;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    NSString *t = title && *title ? @(title) : @"", *m = [NSString stringWithFormat:@"%s%s%s", sub ? sub : "", sub && *sub && guide && *guide ? "\n" : "", guide ? guide : ""];
    NSString *init = initial ? @(initial) : @"", *ph = guide ? @(guide) : @"";
    front_queue_main(DISPATCH_TIME_NOW, ^{
        UIAlertController *ac = [UIAlertController alertControllerWithTitle:t message:m preferredStyle:UIAlertControllerStyleAlert];
        [ac addTextFieldWithConfigurationHandler:^(UITextField *f) { f.text = init; f.placeholder = ph; }];
        [ac addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { (void)x; r = 1; text = ac.textFields.firstObject.text; dispatch_semaphore_signal(done); }]];
        [ac addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction *x) { (void)x; dispatch_semaphore_signal(done); }]];
        UIViewController *vc = nil;
        for (UIScene *s in UIApplication.sharedApplication.connectedScenes) if ([s isKindOfClass:UIWindowScene.class]) for (UIWindow *w in ((UIWindowScene *)s).windows) if (w.isKeyWindow) vc = w.rootViewController;
        if (!vc) { dispatch_semaphore_signal(done); return; }
        dm_gamepad_reset();
        [vc presentViewController:ac animated:YES completion:nil];
    });
    // The guest clock keeps running meanwhile, as on the Switch (hle_swkbd.c): a freeze here as well stopped Octopath Traveler 0's frame loop for as long as the box was up and made its sound stutter
    // (4,977 ms and 2,577 ms frames, 5,181 wakeups a second). The inline keyboard freezes around its own call (hle_swkbd.c)
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    if (!r) return 0;
    snprintf(out, out_cap, "%s", text.UTF8String ? text.UTF8String : "");
    return 1;
}

// Error applet dialog (front.h): a UIAlertController on the main thread while the guest thread waits until dismissed. OK only: an iOS app does not terminate itself, and the
// player can leave a game repeating an error from the app switcher. Resets gamepad/touch inputs like front_user_select and guards vc.isBeingDismissed so a refused presentation never deadlocks.
int front_message(const char *title, const char *text) {
    if (!g_layer) return -1;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    // stringWithUTF8String: both texts are UTF-8 (hle_err.c validates guest text) and taken as literal data; nil only on invalid UTF-8, shown empty.
    NSString *t = (title ? [NSString stringWithUTF8String:title] : nil) ?: @"", *m = (text ? [NSString stringWithUTF8String:text] : nil) ?: @"";
    __block int shown = 0;
    front_queue_main(DISPATCH_TIME_NOW, ^{
        UIViewController *vc = nil;
        for (UIScene *s in UIApplication.sharedApplication.connectedScenes) if ([s isKindOfClass:UIWindowScene.class])
            for (UIWindow *w in ((UIWindowScene *)s).windows) if (w.isKeyWindow) vc = w.rootViewController;
        while (vc.presentedViewController) vc = vc.presentedViewController;
        if (!vc || vc.isBeingDismissed) { dispatch_semaphore_signal(done); return; }
        UIAlertController *ac = [UIAlertController alertControllerWithTitle:t message:m preferredStyle:UIAlertControllerStyleAlert];
        [ac addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { (void)x; dispatch_semaphore_signal(done); }]];
        dm_gamepad_reset();
        shown = 1;
        [vc presentViewController:ac animated:YES completion:nil];
    });
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return shown ? 1 : -1;
}

// Screenshots: the in-game menu's Take Screenshot, or a controller's Capture / Share button, captures the next presented frame asynchronously at the game's cropped presented
// resolution (before screen scaling and without touch/menu overlays; SDR games skip the inverse tone map and PQ HDR games decode to SDR through present_route into BGRA8Unorm).
// Saves directly to the Photos library (add-only permission requested on first use), falling back to DM_ALBUM_DIR (Documents/album/, visible in Files) if Photos is unavailable or denied.
static UIView *g_shot_toast;
static uint64_t g_shot_seq;
static NSString *shot_fallback_dir(void) {
    const char *env = getenv("DM_ALBUM_DIR");
    if (env && *env) return @(env);
    NSString *docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    return docs.length ? [docs stringByAppendingPathComponent:@"album"] : nil;
}
static void shot_flash(void) {
    UIView *host = g_root.view; if (!host) return;
    UIView *f = [[UIView alloc] initWithFrame:host.bounds];
    f.backgroundColor = UIColor.whiteColor; f.alpha = 0.55f; f.userInteractionEnabled = NO;
    f.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [host addSubview:f];
    [UIView animateWithDuration:0.35 animations:^{ f.alpha = 0.0f; } completion:^(BOOL done) { (void)done; [f removeFromSuperview]; }];
}
static void status_toast(NSString *text, NSString *symbol, int flash, int autohide) {
    UIView *host = g_root.view; if (!host) return;
    if (flash) shot_flash();
    [g_shot_toast removeFromSuperview];
    UILabel *label = [UILabel new]; label.text = text; label.font = [UIFont systemFontOfSize:15 weight:UIFontWeightSemibold]; label.textColor = UIColor.whiteColor;
    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:symbol]]; icon.tintColor = UIColor.whiteColor;
    UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[icon, label]]; row.spacing = 8; row.alignment = UIStackViewAlignmentCenter;
    row.translatesAutoresizingMaskIntoConstraints = NO;
    UIView *pill = [UIView new]; pill.backgroundColor = [UIColor colorWithWhite:0 alpha:0.7]; pill.layer.cornerRadius = 20;
    pill.userInteractionEnabled = NO; pill.translatesAutoresizingMaskIntoConstraints = NO;
    [pill addSubview:row]; [host addSubview:pill];
    UILayoutGuide *safe = host.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [row.leadingAnchor constraintEqualToAnchor:pill.leadingAnchor constant:16], [row.trailingAnchor constraintEqualToAnchor:pill.trailingAnchor constant:-16],
        [row.centerYAnchor constraintEqualToAnchor:pill.centerYAnchor], [pill.heightAnchor constraintEqualToConstant:40],
        [pill.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:16], [pill.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-16]]];
    g_shot_toast = pill; pill.alpha = 0.0f;
    [UIView animateWithDuration:0.2 animations:^{ pill.alpha = 1.0f; }];
    if (!autohide) return;
    front_queue_main(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2.2 * NSEC_PER_SEC)), ^{
        if (g_shot_toast != pill) return;
        [UIView animateWithDuration:0.3 animations:^{ pill.alpha = 0.0f; } completion:^(BOOL done) { (void)done; if (g_shot_toast == pill) { [pill removeFromSuperview]; g_shot_toast = nil; } }];
    });
}
static void shot_toast(NSString *text, int flash) { status_toast(text, @"camera.fill", flash, 1); }
static void shot_toast_main(NSString *text, int flash) {
    if ([NSThread isMainThread]) { shot_toast(text, flash); return; }
    front_queue_main(DISPATCH_TIME_NOW, ^{ shot_toast(text, flash); });
}
static NSString *shot_save_fallback(NSString *tmp) {
    NSFileManager *fm = [NSFileManager new];
    NSString *dir = shot_fallback_dir();
    if (!dir.length || ![fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]) {
        unlink(tmp.fileSystemRepresentation);
        return nil;
    }
    NSDateFormatter *df = [NSDateFormatter new];
    df.dateFormat = @"yyyy-MM-dd 'at' HH.mm.ss";
    df.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    NSString *stamp = [df stringFromDate:NSDate.date];
    const char *src = tmp.fileSystemRepresentation;
    for (int n = 1; n <= 999; n++) {
        NSString *name = n == 1 ? [NSString stringWithFormat:@"%@.png", stamp] : [NSString stringWithFormat:@"%@-%d.png", stamp, n];
        NSString *dst = [dir stringByAppendingPathComponent:name];
        if (link(src, dst.fileSystemRepresentation) == 0) { unlink(src); return dst; }
        if (errno == EEXIST) continue;
        if (errno == EXDEV) {
            if ([fm copyItemAtPath:tmp toPath:dst error:nil]) { unlink(src); return dst; }
            if ([fm fileExistsAtPath:dst]) continue;
        }
        break;
    }
    unlink(src);
    return nil;
}
static void shot_finish_fallback(NSString *tmp, const char *why, int is_error) {
    NSString *saved = shot_save_fallback(tmp);
    if (saved) LOG("%sfront end: screenshot saved to Files (%s): %s", is_error ? "[RED] " : "", why, saved.fileSystemRepresentation);
    else LOG("[RED] front end: screenshot not saved (%s; fallback write failed)", why);
    shot_toast_main(saved ? @"Screenshot saved to Files" : @"Screenshot not saved", 0);
}
static void shot_import_photos(CGImageRef img) {
    size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
    NSString *tmp = [NSTemporaryDirectory() stringByAppendingFormat:@"dm-screenshot-%@.png", NSUUID.UUID.UUIDString];
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)tmp.fileSystemRepresentation, (CFIndex)strlen(tmp.fileSystemRepresentation), false);
    CGImageDestinationRef dst = url ? CGImageDestinationCreateWithURL(url, (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL) : NULL;
    if (dst) CGImageDestinationAddImage(dst, img, NULL);
    BOOL wrote = dst && CGImageDestinationFinalize(dst);
    if (dst) CFRelease(dst); if (url) CFRelease(url);
    if (!wrote) {
        unlink(tmp.fileSystemRepresentation);
        LOG("[RED] front end: screenshot PNG encode failed (%zux%zu)", w, h);
        shot_toast_main(@"Screenshot not saved", 0);
        return;
    }
    // Guard against TCC SIGABRT in custom front ends or harnesses that omit NSPhotoLibraryAddUsageDescription
    id usage = [NSBundle.mainBundle objectForInfoDictionaryKey:@"NSPhotoLibraryAddUsageDescription"];
    if (![usage isKindOfClass:NSString.class] || ![usage length]) {
        shot_finish_fallback(tmp, "NSPhotoLibraryAddUsageDescription missing from Info.plist", 0);
        return;
    }
    void (^commit)(PHAuthorizationStatus) = ^(PHAuthorizationStatus st) {
        if (st != PHAuthorizationStatusAuthorized && st != PHAuthorizationStatusLimited) {
            shot_finish_fallback(tmp, "Photos add permission not granted", 0);
            return;
        }
        [[PHPhotoLibrary sharedPhotoLibrary] performChanges:^{
            [PHAssetChangeRequest creationRequestForAssetFromImageAtFileURL:[NSURL fileURLWithPath:tmp]];
        } completionHandler:^(BOOL success, NSError *error) {
            if (success) {
                unlink(tmp.fileSystemRepresentation);
                LOG("front end: screenshot saved to Photos (%zux%zu)", w, h);
                shot_toast_main(@"Screenshot saved to Photos", 0);
            } else {
                shot_finish_fallback(tmp, error.localizedDescription.UTF8String ?: "Photos import failed", 1);
            }
        }];
    };
    PHAuthorizationStatus st = [PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelAddOnly];
    if (st == PHAuthorizationStatusNotDetermined) [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelAddOnly handler:commit];
    else commit(st);
}
static void shot_capture_cb(void *cgimage, void *ctx) {
    uint64_t seq = (uint64_t)(uintptr_t)ctx;
    if (!cgimage) {
        front_queue_main(DISPATCH_TIME_NOW, ^{
            if (seq == g_shot_seq) shot_toast(@"Screenshot not saved", 0);
        });
        return;
    }
    CGImageRef img = CGImageRetain((CGImageRef)cgimage);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        shot_import_photos(img);
        CGImageRelease(img);
    });
}
void front_screenshot_take(void) {
    if (![NSThread isMainThread]) { front_queue_main(DISPATCH_TIME_NOW, ^{ front_screenshot_take(); }); return; }
    if (!g_root || !g_layer || UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return;
    uint64_t seq = ++g_shot_seq;
    shot_toast(@"Saving screenshot…", 1);
    uint64_t cap = dm_gfx_capture_next(shot_capture_cb, (void *)(uintptr_t)seq);
    // Cancel only if no frame presents within 3 s; once grab_capture pops the callback, cancel is a no-op and never races with the Photos permission alert.
    if (cap) front_queue_main(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3.0 * NSEC_PER_SEC)), ^{
        dm_gfx_capture_cancel(cap);
    });
}

// Clean in-game quit (GameMenu.swift): when a game holds Horizon's exit lock (nn::oe::EnterExitRequestHandlingSection),
// deliver AppletMessage 4 (ExitRequest) and wait up to Horizon's 15 s timeout for LeaveExitRequestHandlingSection so
// buffered saves are written and committed (The Wolf Among Us Remastered, GitHub issue #4317; KINGDOM HEARTS II FINAL MIX, #4008).
// Then flush any newly committed cloud saves and run dm_host_shutdown() for a clean pipeline archive, session event and exit.
static _Atomic int g_quit_started;
static _Atomic int g_quit_finishing;
static _Atomic uint64_t g_quit_gen;
static _Atomic uint64_t g_quit_timeout_ns = 15ull * NSEC_PER_SEC;
static void ios_quit_finish(uint64_t gen) {
    if (atomic_load(&g_quit_gen) != gen || atomic_exchange(&g_quit_finishing, 1)) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        if (!save_sync_flush(5000))
            LOG("front end: the save did not reach the cloud before quitting; it goes at the next start");
        dm_host_shutdown("in-game quit");
    });
}
// Called on the guest thread from LeaveExitRequestHandlingSection once depth returns to 0 after message 4.
// Never returns to the guest: matches front_mac.m quit_after_unlock so the guest cannot start a second teardown
// while the background queue flushes cloud saves and shuts the host down.
static _Noreturn void ios_quit_after_unlock(void) {
    ios_quit_finish(atomic_load(&g_quit_gen));
    for (;;) pause();
}
void front_ios_quit_reset_for_test(uint64_t timeout_ns) {
    atomic_fetch_add(&g_quit_gen, 1);
    atomic_store(&g_quit_started, 0);
    atomic_store(&g_quit_finishing, 0);
    atomic_store(&g_quit_timeout_ns, timeout_ns ? timeout_ns : 15ull * NSEC_PER_SEC);
}
void front_ios_quit(void) {
    if (![NSThread isMainThread]) { dispatch_async(dispatch_get_main_queue(), ^{ front_ios_quit(); }); return; }
    if (!g_layer) return;
    if (atomic_exchange(&g_quit_started, 1)) return;
    uint64_t gen = atomic_load(&g_quit_gen);
    dm_gamepad_reset();
    if (!dm_oe_request_exit(ios_quit_after_unlock)) {
        status_toast(@"Quitting…", @"rectangle.portrait.and.arrow.right", 0, 0);
        ios_quit_finish(gen);
        return;
    }
    status_toast(@"Saving and quitting…", @"rectangle.portrait.and.arrow.right", 0, 0);
    uint64_t wait_ns = atomic_load(&g_quit_timeout_ns);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)wait_ns),
                   dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        if (atomic_load(&g_quit_gen) != gen || atomic_load(&g_quit_finishing)) return;
        LOG("[RED] oe: the game did not leave the exit request handling section within %.1f s of message 4: quitting anyway, as Horizon ends it",
            wait_ns / 1e9);
        ios_quit_finish(gen);
    });
}

// Save write failed (most likely the phone's storage is full): show a notice on the main thread without blocking the game. hle_fs.c calls this when a save transaction is refused or a mount has to fall back to read-only;
// the iOS front end used not to implement it, so there was only a log line and the player never learned that progress was not being saved
void front_save_failed(int err) {
    LOG("front end: save data write failed errno=%d, telling the player", err);
    front_queue_main(DISPATCH_TIME_NOW, ^{
        UIViewController *vc = nil;
        for (UIScene *s in UIApplication.sharedApplication.connectedScenes) if ([s isKindOfClass:UIWindowScene.class]) for (UIWindow *w in ((UIWindowScene *)s).windows) if (w.isKeyWindow) vc = w.rootViewController;
        while (vc.presentedViewController) vc = vc.presentedViewController;
        if (!vc) { LOG("[RED] front end: no window for the save-failure alert errno=%d", err); return; }
        NSString *m = err == ENOSPC ? @"Storage is full, so progress was not saved. Free up space and save again."
                                    : [NSString stringWithFormat:@"Saving failed (errno %d); progress was not saved.", err];
        UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Save failed" message:m preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        [vc presentViewController:a animated:YES completion:nil];
    });
}

// Audio session: the frames RemoteIO asks for in each callback follow the I/O buffer duration, about 21 ms by default on iOS (1024 frames at 48 kHz). The game keeps only 4 blocks × 5 ms = 20 ms in flight,
// so every callback came up 1.3 ms short and was zero-filled, about 47 gaps per second (crackling; reproducible on the Mac by forcing 1024-frame callbacks: 1999 underruns in 2000 callbacks). Ask for 5 ms and the system picks the nearest it supports;
// the category is Playback, as a game's or media app's: the ring / silent switch does not mute it (the default SoloAmbient follows the switch, which silenced the game whenever the phone was on silent) and it still interrupts other apps' audio.
// Set once at boot and again on return to the foreground (the system may reset it after an interruption)
static int g_session_off;   // the last activation failed (another app or a call still held the session): tried again when the app becomes active
// Default to stereo (2 channels, clamped to the route's maximum on mono routes): unlike macOS, iOS has no HDMI speaker-layout setting or API
// (AVAudioSession.supportedOutputChannelLayouts is empty for HDMI), and many USB-C HDMI adapters and TVs advertise 6-8 channels in EDID while only playing 2-ch LPCM.
// Set DM_AUDIO_CHANNELS=6 (or 0 / auto) for 5.1 on routes with maximumOutputNumberOfChannels >= 6. Asked at activation and on each route change (front_ios_audio_watch),
// including an explicit 2-channel request when an HDMI route opens at 6 channels on its own (GitHub issue #3826)
static void front_ios_audio_channels(AVAudioSession *s) {
    NSError *e = nil;
    NSInteger most = s.maximumOutputNumberOfChannels;
    const char *env = getenv("DM_AUDIO_CHANNELS");
    dm_ios_audio_channel_plan plan = dm_ios_audio_channel_plan_for(most, s.outputNumberOfChannels, s.preferredOutputNumberOfChannels, env);
    if (plan.invalid_env)
        LOG("audio session: ignoring invalid DM_AUDIO_CHANNELS=\"%s\"; using stereo (expected 2, 6, 0, or auto)", env);
    if (plan.capped)
        LOG("audio session: output channels capped to 2 (%s)", plan.from_env ? "DM_AUDIO_CHANNELS" : "iOS default; set DM_AUDIO_CHANNELS=6 for 5.1");
    if (plan.set_preferred && ![s setPreferredOutputNumberOfChannels:plan.want error:&e])
        LOG("[RED] audio session: %ld output channels could not be set: %s", (long)plan.want, e.localizedDescription.UTF8String);
    LOG("audio session: route %s, output channels %ld (route maximum %ld)", s.currentRoute.outputs.firstObject.portType.UTF8String ?: "(none)", (long)s.outputNumberOfChannels, (long)most);
}
void front_ios_audio_session(void) {
    AVAudioSession *s = AVAudioSession.sharedInstance; NSError *e = nil;
    // Mix with other apps while muted so music or podcasts keep playing; otherwise keep exclusive Playback so the ring/silent switch does not mute the game.
    AVAudioSessionCategoryOptions opts = dm_audio_muted() ? AVAudioSessionCategoryOptionMixWithOthers : 0;
    if (![s setCategory:AVAudioSessionCategoryPlayback withOptions:opts error:&e]) LOG("[RED] audio session category could not be set: %s", e.localizedDescription.UTF8String);
    [s setPreferredSampleRate:48000 error:nil];
    if (![s setPreferredIOBufferDuration:0.005 error:&e]) LOG("[RED] audio session I/O buffer duration could not be set: %s", e.localizedDescription.UTF8String);
    g_session_off = ![s setActive:YES error:&e];
    if (g_session_off) LOG("[RED] audio session activation failed: %s", e.localizedDescription.UTF8String);
    LOG("audio session: sample rate %.0f Hz, I/O buffer %.2f ms (asked for 5 ms)", s.sampleRate, s.IOBufferDuration * 1000);
    front_ios_audio_channels(s);
}
// The channels the route takes now (hle_audio.c decides the output from it: six only when the session has six)
int dm_ios_output_channels(void) { return (int)AVAudioSession.sharedInstance.outputNumberOfChannels; }

// Real audio output is suspended (the silent sink paces the game) while the app is in the background or another audio session has interrupted ours (Siri, an alarm, a call).
// Without the interruption observer the AudioUnits stayed "started" while iOS no longer called them, and a game waiting for its buffers back lost its sound until restart.
// All of this runs on the main queue, like the scene callbacks
static int g_audio_bg, g_audio_intr;
static void front_ios_audio_apply(void) { dm_audio_suspend(g_audio_bg || g_audio_intr); }
static void front_ios_audio_mute_changed(void) { if (!g_audio_bg && !g_audio_intr) front_ios_audio_session(); }
static BOOL front_ios_same_outputs(NSArray<AVAudioSessionPortDescription *> *previous, NSArray<AVAudioSessionPortDescription *> *current) {
    if (previous.count != current.count) return NO;
    for (NSUInteger i = 0; i < current.count; i++) {
        AVAudioSessionPortDescription *a = previous[i], *b = current[i];
        if (![a.UID isEqualToString:b.UID] || ![a.portType isEqualToString:b.portType]) return NO;
    }
    return YES;
}
static void front_ios_audio_watch(void) {
    front_watch_notification(AVAudioSessionInterruptionNotification, ^(NSNotification *n) {
        NSUInteger type = [n.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue], reason = [n.userInfo[AVAudioSessionInterruptionReasonKey] unsignedIntegerValue];
        if (type == AVAudioSessionInterruptionTypeBegan) { LOG("audio session: interrupted (reason %lu)", (unsigned long)reason); g_audio_intr = 1; }
        else {
            LOG("audio session: interruption ended"); g_audio_intr = 0;
            if (!g_audio_bg) front_ios_audio_session();
        }
        front_ios_audio_apply();
    });
    // Reapply the channel preference first. A changed output can also interrupt callbacks at the same channel count.
    front_watch_notification(AVAudioSessionRouteChangeNotification, ^(NSNotification *n) {
        NSUInteger reason = [n.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue];
        AVAudioSession *session = AVAudioSession.sharedInstance;
        AVAudioSessionRouteDescription *previous = n.userInfo[AVAudioSessionRouteChangePreviousRouteKey];
        BOOL moved = previous ? !front_ios_same_outputs(previous.outputs, session.currentRoute.outputs)
                              : reason != AVAudioSessionRouteChangeReasonCategoryChange;
        if (!moved && reason == AVAudioSessionRouteChangeReasonCategoryChange) return;
        int old_channels = dm_audio_route();
        front_ios_audio_channels(session);
        if (moved || (session.outputNumberOfChannels >= 6 ? 6 : 2) != old_channels) {
            LOG("audio session: output route changed (reason %lu)", (unsigned long)reason);
            dm_audio_route_changed();
        }
    });
    front_watch_notification(AVAudioSessionMediaServicesWereResetNotification, ^(NSNotification *n) {
        (void)n; LOG("audio session: the media services were reset; setting the session and the outputs up again");
        front_ios_audio_session(); dm_audio_reset();
    });
}

// Scene lifecycle (called by SceneDelegate in main.m): 0 resign active, 1 enter background, 2 return to foreground, 3 become active.
// The screen stays on while the game is active: only touches reset the idle timer, so with a controller (or during a cutscene) the screen dimmed and locked mid-game
// Cloud saves (save_sync.h): what the game committed goes out before iOS suspends the app, without the sender's quiet wait. iOS gives a background task about half a minute
static void save_sync_background(void) {
    UIApplication *app = UIApplication.sharedApplication;
    __block UIBackgroundTaskIdentifier task = UIBackgroundTaskInvalid;
    void (^end)(void) = ^{ if (task != UIBackgroundTaskInvalid) { [app endBackgroundTask:task]; task = UIBackgroundTaskInvalid; } };   // on the main queue, as the expiry handler runs
    task = [app beginBackgroundTaskWithName:@"cloud save" expirationHandler:end];
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
    if (!g_front_saves) g_front_saves = dispatch_group_create();
    dispatch_group_t pending = g_front_saves;
    dispatch_group_enter(pending);
    dispatch_block_t finish = ^{ end(); dispatch_group_leave(pending); };
#else
    dispatch_block_t finish = end;
#endif
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        if (!save_sync_flush(20000)) LOG("front end: the save did not reach the cloud before the app was suspended; it goes after the next save or at the next start");
        dispatch_async(dispatch_get_main_queue(), finish);
    });
}

void front_ios_focus_event(int ev) {
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
    if (!(atomic_load(&g_front_epoch) & 1)) return;
#endif
    if (!g_layer) return;
    switch (ev) {
        case 0: quit_close(); dm_movie_active(0); dm_gamepad_inactive(); dm_focus_set(2); break;
        case 1:
            UIApplication.sharedApplication.idleTimerDisabled = NO;
            dm_focus_set(3);
            g_audio_bg = 1;
            front_ios_audio_apply();
            guest_clock_freeze_for(1, 1);
            save_sync_background();
            dm_gfx_suspend(1);
            break;
        case 2: dm_gfx_suspend(0); guest_clock_freeze_for(1, 0); front_ios_audio_session(); g_audio_bg = 0; front_ios_audio_apply(); dm_focus_set(2); break;
        case 3:   // Becoming active again also ends an interruption whose "ended" never came (not every one sends it), and retries a session that would not activate on the way back
            UIApplication.sharedApplication.idleTimerDisabled = YES;
            if (g_audio_intr) { LOG("audio session: active again with no interruption-ended notice; resuming"); g_audio_intr = 0; g_session_off = 1; }
            if (g_session_off) front_ios_audio_session();
            front_ios_audio_apply(); dm_gamepad_active(); dm_focus_set(1); dm_movie_active(1);
            dm_prewarm_upload_schedule();
            break;
    }
}

// ---- Quit to the launcher (LNPANDY/NX2Apple#421) ----
// Two ways open the quit prompt (quit_prompt.h) over the game: Quit at the end of the in-game menu (the gear at the top centre, GameMenu.swift, which stays while
// a controller hides the other touch controls), and holding a controller's Home button for 2 seconds (home_quit.h, as on the Mac; the indicator at the top fills
// while it is held). A tap on Quit or A quits, a tap on Cancel or outside the card, B or a new press of Home closes it. While it is open the game is told it lost
// the focus, as the Switch's HOME menu does, and gets no touch or controller input.
// A shelf-capable TonTon game returns its window only after retirement.
// Standalone builds flush saves and end the single-game process.
// DM_HOME_QUIT=0 turns the Home hold off. DM_HOME_QUIT_TEXT carries the texts in the player's language, one per line (home_quit.h's order). Missing lines follow the selected language.
@interface DmQuitView : UIView
@property (nonatomic) qp_layout layout;
@property (nonatomic, strong) CALayer *prompt, *actions;
@property (nonatomic) int down;          // what the touch went down on (QP_HIT_*); a tap counts when it is released on the same thing
@property (nonatomic) double opened;     // a touch in the first moments after the prompt opened is not taken: a second tap meant for the menu or the game
@end
static home_quit g_hq; static int g_hq_on = -1, g_hq_busy;
static NSArray<NSString *> *g_hq_text;
static DmQuitView *g_hq_view; static CALayer *g_hq_hold; static CAShapeLayer *g_hq_ring; static NSTimer *g_hq_timer;
static void quit_changed(hq_phase was, hq_phase now, GCController *holder);
static void quit_touch(int hit);
void front_ios_quit_poll(void);

@implementation DmQuitView
- (void)touchesBegan:(NSSet<UITouch *> *)ts withEvent:(UIEvent *)e {
    self.down = CACurrentMediaTime() - self.opened < 0.25 ? -1 : qp_hit(&_layout, [ts.anyObject locationInView:self]);
    [self press:self.down == QP_HIT_QUIT ? 0 : self.down == QP_HIT_CANCEL ? 1 : -1];
}
- (void)touchesEnded:(NSSet<UITouch *> *)ts withEvent:(UIEvent *)e {
    int hit = qp_hit(&_layout, [ts.anyObject locationInView:self]), down = self.down;
    [self press:-1]; self.down = -1;
    if (down >= 0 && hit == down && hit != QP_HIT_NONE) quit_touch(hit);
}
- (void)touchesCancelled:(NSSet<UITouch *> *)ts withEvent:(UIEvent *)e { [self press:-1]; self.down = -1; }
- (void)press:(int)i {   // a pill held down dims a little, as a button does
    NSArray<CALayer *> *pills = self.actions.sublayers;
    [CATransaction begin]; [CATransaction setDisableActions:YES];
    for (NSUInteger k = 0; k < pills.count; k++) pills[k].opacity = (int)k == i ? 0.7 : 1;
    [CATransaction commit];
}
- (BOOL)isAccessibilityElement { return NO; }
@end

static NSString *quit_text(int i) { return g_hq_text[i]; }
static void quit_start(void) {
    if (g_hq_on >= 0) return;
    g_hq_on = hq_enabled(getenv("DM_HOME_QUIT"));
    g_hq_text = dm_current_quit_words();
    LOG("front end: hold the Home button to quit %s", g_hq_on ? "is on" : "is off (DM_HOME_QUIT=0)");
}
static void quit_buttons(int *home, int *a, int *b, GCController *__strong *holder) {
    *home = *a = *b = 0;
    for (GCController *c in GCController.controllers) {
        GCExtendedGamepad *g = c.extendedGamepad; if (!g) continue;
        if (g.buttonHome.isPressed) { *home = 1; if (!*holder) *holder = c; }
        *a |= g.buttonA.isPressed; *b |= g.buttonB.isPressed;
    }
}
static void quit_hide_hold(void) { [g_hq_timer invalidate]; g_hq_timer = nil; [g_hq_hold removeFromSuperlayer]; g_hq_hold = nil; g_hq_ring = nil; }
static void quit_hide_prompt(void) {
    DmQuitView *v = g_hq_view; g_hq_view = nil; if (!v) return;
    [UIView animateWithDuration:0.18 animations:^{ v.alpha = 0; } completion:^(BOOL done) { (void)done; [v removeFromSuperview]; }];
    UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, nil);
}
static UIImage *quit_glyph(NSString *symbol, NSString *fallback) {
    UIImageSymbolConfiguration *cfg = [UIImageSymbolConfiguration configurationWithPointSize:48 weight:UIImageSymbolWeightMedium];
    return [UIImage systemImageNamed:symbol ?: fallback withConfiguration:cfg] ?: [UIImage systemImageNamed:fallback withConfiguration:cfg];
}
static void quit_show_prompt(GCController *holder) {
    UIView *root = g_root.view; if (!root) return;
    GCController *pad = holder; if (!pad) for (GCController *c in GCController.controllers) if (c.extendedGamepad) { pad = c; break; }
    GCExtendedGamepad *g = pad.extendedGamepad;   // with a controller the pills show its own A and B, with touch alone the words only
    DmQuitView *v = [[DmQuitView alloc] initWithFrame:root.bounds];
    v.multipleTouchEnabled = NO; v.down = -1; v.opened = CACurrentMediaTime();
    v.layout = qp_layout_make(root.bounds.size, quit_text(HQ_TEXT_TITLE), quit_text(HQ_TEXT_NOTE), quit_text(HQ_TEXT_QUIT), quit_text(HQ_TEXT_CANCEL), g != nil);
    UIImage *ga = g ? quit_glyph(g.buttonA.sfSymbolsName, @"a.circle") : nil, *gb = g ? quit_glyph(g.buttonB.sfSymbolsName, @"b.circle") : nil;
    CALayer *actions = nil; qp_layout l = v.layout;
    v.prompt = qp_prompt_layer(root.bounds, &l, quit_text(HQ_TEXT_TITLE), quit_text(HQ_TEXT_NOTE), quit_text(HQ_TEXT_QUIT), quit_text(HQ_TEXT_CANCEL),
                               ga.CGImage, gb.CGImage, MAX(root.traitCollection.displayScale, 1), &actions);
    v.actions = actions;
    [v.layer addSublayer:v.prompt];
    // VoiceOver reads the title and the note and offers the two actions
    UIAccessibilityElement *(^element)(NSString *, CGRect, UIAccessibilityTraits) = ^(NSString *label, CGRect frame, UIAccessibilityTraits traits) {
        UIAccessibilityElement *x = [[UIAccessibilityElement alloc] initWithAccessibilityContainer:v];
        x.accessibilityLabel = label; x.accessibilityFrameInContainerSpace = frame; x.accessibilityTraits = traits; return x;
    };
    v.accessibilityElements = @[element([NSString stringWithFormat:@"%@ %@", quit_text(HQ_TEXT_TITLE), quit_text(HQ_TEXT_NOTE)], l.card, UIAccessibilityTraitHeader),
                                element(quit_text(HQ_TEXT_QUIT), l.quit, UIAccessibilityTraitButton), element(quit_text(HQ_TEXT_CANCEL), l.cancel, UIAccessibilityTraitButton)];
    v.alpha = 0; [root addSubview:v];
    [UIView animateWithDuration:0.18 animations:^{ v.alpha = 1; }];
    g_hq_view = v;
    UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, v.accessibilityElements.firstObject);
}
// Both quit paths keep blocking waits off the main queue.
static void quit_now(void) {
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
    // Both the gear and controller Home enter here. The library owns the
    // process. A refusal must return control to the player, never exit().
    g_hq_view.userInteractionEnabled = NO;
    front_ios_classic_request_return(^(NSString *message, BOOL retry) {
        if (retry) {
            g_hq = (home_quit){0};
            quit_hide_prompt();
            dm_focus_set(1);
            dm_gamepad_pads_read();
        }
        shot_toast(message, 0);
    });
#else
    LOG("front end: quit from the quit prompt, the app closes (one game per process)");
    g_hq_view.userInteractionEnabled = NO;
    [CATransaction begin]; [CATransaction setAnimationDuration:0.2]; g_hq_view.actions.opacity = 0.4; [CATransaction commit];
    UIApplication.sharedApplication.idleTimerDisabled = NO;
    front_ios_quit();
#endif
}
static void quit_changed(hq_phase was, hq_phase now, GCController *holder) {
    if (was == HQ_HOLDING) quit_hide_hold();
    switch (now) {
    case HQ_HOLDING:
        g_hq_timer = [NSTimer scheduledTimerWithTimeInterval:1.0 / 60 repeats:YES block:^(NSTimer *t) { (void)t; front_ios_quit_poll(); }];
        break;
    case HQ_PROMPT:
        dm_gamepad_reset();   // nothing the touch gamepad or a controller held stays pressed while the prompt is open
        dm_focus_set(2);
        quit_show_prompt(holder);
        LOG("front end: quit prompt open (%s)", holder ? "Home held" : "the in-game menu");
        break;
    case HQ_SETTLE:
        quit_hide_prompt(); dm_focus_set(1);
        LOG("front end: quit prompt closed, the game goes on");
        break;
    case HQ_IDLE:
        if (was == HQ_SETTLE) dm_gamepad_pads_read();   // the game reads the controllers again, as they are now
        break;
    case HQ_MENU: case HQ_PAUSED: break;   // desktop-only Home menu
    case HQ_QUIT:
        quit_now();
        break;
    }
}
void front_ios_quit_poll(void) {   // DmGamepad.m on a controller's change, and the hold's timer (main queue)
    quit_start();
    if (!g_hq_on || !g_root.game || g_hq_busy) return;
    g_hq_busy = 1;
    int home, a, b; GCController *holder = nil; quit_buttons(&home, &a, &b, &holder);
    double now = CACurrentMediaTime();
    hq_phase was = g_hq.phase, ph = hq_step(&g_hq, now, home, a, b);
    if (ph != was) quit_changed(was, ph, holder);
    double fill = hq_ring(&g_hq, now);
    if (fill >= 0) {
        if (!g_hq_hold) {
            CAShapeLayer *ring = nil; UIView *root = g_root.view;
            g_hq_hold = qp_hold_layer(root.bounds, quit_text(HQ_TEXT_HOLD), MAX(root.traitCollection.displayScale, 1), &ring); g_hq_ring = ring;
            [root.layer addSublayer:g_hq_hold];
        }
        qp_hold_set(g_hq_ring, fill);
    }
    g_hq_busy = 0;
}
static void quit_open(void) {   // the in-game menu's Quit
    quit_start();
    if (!g_root.game) return;
    int home, a, b; GCController *holder = nil; quit_buttons(&home, &a, &b, &holder);
    hq_phase was = g_hq.phase;
    if (hq_touch_open(&g_hq, home, a, b) != was) quit_changed(was, HQ_PROMPT, nil);
}
static void quit_touch(int hit) {   // DmQuitView: a tap on Quit, on Cancel or outside the card
    hq_phase was = g_hq.phase, now = hit == QP_HIT_QUIT ? hq_touch_quit(&g_hq) : hq_touch_cancel(&g_hq);
    if (now == was) return;
    quit_changed(was, now, nil);
    if (now == HQ_SETTLE) front_ios_quit_poll();   // with every button up the game has its input again at once
}
int front_ios_quit_blocks_input(void) { return hq_blocks_input(g_hq.phase); }
static void quit_close(void) {   // the app is leaving the foreground: whatever is shown closes, a Home still held needs a new press
    if (g_hq.phase == HQ_IDLE || g_hq.phase == HQ_QUIT) return;
    if (g_hq.phase == HQ_PROMPT || g_hq.phase == HQ_SETTLE) LOG("front end: quit prompt closed, the app left the foreground");
    hq_cancel(&g_hq); quit_hide_hold(); quit_hide_prompt();
}
// The in-game menu's last item: "Quit <game>" (the prompt's title without its question mark), destructive, opening the prompt. A retained UIMenu (DmGameMenu.h)
void *dm_quit_menu(void) {
    quit_start();
    g_hq_text = dm_current_quit_words();
    NSString *title = dm_quit_menu_title(g_hq_text);
    UIAction *quit = [UIAction actionWithTitle:title image:[UIImage systemImageNamed:@"xmark.circle"] identifier:nil handler:^(UIAction *a) { (void)a; quit_open(); }];
    quit.attributes = UIMenuElementAttributesDestructive;
    return (void *)CFBridgingRetain([UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:@[quit]]);
}
// The Home button setting for apps, once, when the first controller is there (GameController reads it only while one is connected): the Home hold works when
// the app decides ("app"). Either way the in-game menu's Quit stays, as the gear stays with a controller
void front_ios_quit_controllers(void) {
    quit_start();
#if defined(__IPHONE_27_0)
    if (@available(iOS 27.0, *)) {
        static int done; if (done || !g_hq_on) return;
        int any = 0; for (GCController *c in GCController.controllers) if (c.extendedGamepad) any = 1;
        if (!any) return;
        done = 1;
        GCControllerHomeButtonSettingCustomizationStatus by = GCControllerHomeButtonSettingCustomizationDefault; NSError *err = nil;
        GCControllerHomeButtonSettingInAppAction v = [[GCControllerHomeButtonSettingsManager new] readControllerHomeButtonInAppAction:&by withError:&err];
        LOG("front end: Home button in apps: %s (%s)%s%s", hq_in_app_name((long)v),
            by == GCControllerHomeButtonSettingCustomizationUser ? "set by the player" : "the system's default", err ? ", " : "", err ? err.localizedDescription.UTF8String : "");
        return;
    }
#endif
    static int said; if (!said++) LOG("front end: the Home button setting is read on iOS 27, the Home hold works where the system lets the press through");
}
#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
// Main thread only. The owner must first dismiss or refuse to switch while a
// game modal still owns a guest wait. Keep the layer alive until GPU quiescence.
int front_ios_classic_close_admission(void) {
    if (!NSThread.isMainThread || !g_root) return 0;
    if (!(atomic_load(&g_front_epoch) & 1)) return 0;
    atomic_fetch_add(&g_front_epoch, 1);
    for (id token in g_session_observers) [NSNotificationCenter.defaultCenter removeObserver:token];
    g_session_observers = nil;
    [g_fps_timer invalidate]; g_fps_timer = nil;
    quit_hide_hold();
    g_root.view.userInteractionEnabled = NO;
    dm_gamepad_classic_close();
    dm_haptics_apple_classic_close();
    return 1;
}

// Call on the exit worker. The main queue must remain available for the
// UIApplication background-task acknowledgement before returning to shelf.
int front_ios_classic_wait_save_tasks(uint64_t timeout_ns) {
    if (NSThread.isMainThread || (atomic_load(&g_front_epoch) & 1)) return 0;
    dispatch_group_t pending = g_front_saves;
    return !pending || !dispatch_group_wait(pending, dispatch_time(DISPATCH_TIME_NOW, (int64_t)MIN(timeout_ns, INT64_MAX)));
}

void front_ios_classic_release_views(void) {
    // The owner has stopped the guest, physical input and GPU before calling.
    if (!NSThread.isMainThread || (atomic_load(&g_front_epoch) & 1)) return;
    [g_hq_view removeFromSuperview]; g_hq_view = nil; g_hq_text = nil;
    [g_shot_toast removeFromSuperview]; g_shot_toast = nil;
    [g_prog removeFromSuperview]; g_prog = nil;
    g_prog_count = nil; g_prog_bar = nil; g_prog_title = nil;
    [g_root.game removeFromSuperview]; g_root.game = nil;
    [g_root.pad removeFromSuperview]; g_root.pad = nil;
    [g_root.fps removeFromSuperview]; g_root.fps = nil;
    g_layer = nil;
    g_tv = nil;
    g_root = nil;
    g_front_saves = nil;
    UIApplication.sharedApplication.idleTimerDisabled = NO;
}
#endif

#endif
