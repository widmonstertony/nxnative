#pragma once
#import <UIKit/UIKit.h>
#import <objc/runtime.h>
#include <stdlib.h>
#include <string.h>

// Hosts that predate the live menu still own their pad and input latches.
// Ask the existing pad to release touches and change layout. Never create a
// second virtual controller, which would also hide the original controls.
@protocol TTRetainedPad <NSObject>
- (void)reset;
- (void)nextLayout;
- (void)applyLayout;
- (int)padLayout;
- (void)setPadLayout:(int)mode;
@end

static NSString *TTControlText(NSString *english, NSString *simplified, NSString *traditional) {
    const char *value = getenv("DM_LANG");
    NSString *lang = value && *value && strcmp(value, "auto") ? @(value) : NSLocale.preferredLanguages.firstObject;
    NSString *tag = lang.lowercaseString;
    if (![tag hasPrefix:@"zh"]) return english;
    return [tag containsString:@"hant"] || [tag containsString:@"tw"] || [tag containsString:@"hk"]
        ? traditional : simplified;
}

@interface TTGameControls : UIButton
@property(nonatomic, weak) UIView<TTRetainedPad> *pad;
@property(nonatomic, weak) UILabel *fpsLabel;
@property(nonatomic, copy) NSString *game;
@property(nonatomic) CGFloat padSize;
@end

// Only the old TonTon DmGamepad classes use this layout. They predate
// the public layout setters. Keep the controller's hit testing, artwork,
// and direct touchscreen forwarding in sync when a keyboard is attached.
static BOOL TTLegacyPad(UIView *pad) {
    return [pad respondsToSelector:@selector(applyLayout)] &&
        class_getInstanceVariable(pad.class, "_controls") &&
        class_getInstanceVariable(pad.class, "_padOff") &&
        class_getInstanceVariable(pad.class, "_tap") &&
        class_getInstanceVariable(pad.class, "_full") &&
        [[pad valueForKey:@"controls"] isKindOfClass:CALayer.class];
}

@implementation TTGameControls
- (BOOL)showsPad {
    return ![NSUserDefaults.standardUserDefaults boolForKey:[self preference:@"hidePad"]];
}
- (void)syncVisibility {
    UIView *pad = self.pad;
    if (!TTLegacyPad(pad)) return;
    BOOL hide = !self.showsPad;
    CALayer *controls = [pad valueForKey:@"controls"];
    if ([[pad valueForKey:@"padOff"] boolValue] == hide && controls.hidden == hide) return;
    [self.pad reset];
    [pad setValue:@(hide) forKey:@"padOff"];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    controls.hidden = hide;
    [CATransaction commit];
}
- (int)mode {
    if ([self.pad respondsToSelector:@selector(padLayout)]) return [self.pad padLayout];
    return [[self.pad valueForKey:@"tap"] boolValue] ? 2 : [[self.pad valueForKey:@"full"] boolValue];
}
- (void)setMode:(int)mode {
    UIView<TTRetainedPad> *pad = self.pad;
    if (!pad || mode < 0 || mode > 2) return;
    if ([pad respondsToSelector:@selector(setPadLayout:)]) {
        [pad setPadLayout:mode];
    } else if (TTLegacyPad(pad)) {
        [pad reset];
        [pad setValue:@(mode == 1) forKey:@"full"];
        [pad setValue:@(mode == 2) forKey:@"tap"];
        [pad applyLayout];
        [pad setNeedsLayout];
    }
    [NSUserDefaults.standardUserDefaults setInteger:mode forKey:[self preference:@"layout"]];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:[self preference:@"hidePad"]];
    [self syncVisibility];
}
- (void)restoreGear {
    NSString *pos = [NSUserDefaults.standardUserDefaults stringForKey:[self preference:@"position"]];
    if (pos) { [self placeAt:CGPointFromString(pos)]; return; }
    [self placeAt:CGPointMake(0.5, 0)];
}
- (NSString *)preference:(NSString *)field {
    return [NSString stringWithFormat:@"tonton.game.%@.touch.%@", self.game, field];
}
- (NSInteger)percent:(NSString *)field {
    NSInteger v = [NSUserDefaults.standardUserDefaults integerForKey:[self preference:field]];
    return v > 0 && v <= 120 ? v : 100;
}
- (void)apply {
    UIView<TTRetainedPad> *p = self.pad;
    if (p) {
        if ([p respondsToSelector:@selector(reset)]) [p reset];
        [self syncVisibility];
        p.alpha = MIN(1, [self percent:@"opacity"] / 100.0);
        CGFloat scale = MAX(80, [self percent:@"size"]) / 100.0;
        if (scale != self.padSize) {
            // Preserve the full input rectangle. UIKit inverts the same
            // transform when reporting touch locations to the pad.
            CGRect frame = p.frame;
            p.transform = CGAffineTransformIdentity;
            p.bounds = CGRectMake(0, 0, frame.size.width / scale, frame.size.height / scale);
            p.center = CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame));
            p.transform = CGAffineTransformMakeScale(scale, scale);
            self.padSize = scale;
            [p setNeedsLayout];
        }
    }
    self.fpsLabel.hidden = [NSUserDefaults.standardUserDefaults boolForKey:[self preference:@"hideFPS"]];
    self.alpha = [self percent:@"gear"] / 100.0;
}
- (UIMenu *)choices:(NSString *)title key:(NSString *)key values:(NSArray<NSNumber *> *)values {
    NSMutableArray *items = [NSMutableArray array];
    for (NSNumber *v in values) {
        __weak TTGameControls *owner = self;
        UIAction *a = [UIAction actionWithTitle:[v.stringValue stringByAppendingString:@"%"] image:nil identifier:nil
             handler:^(__kindof UIAction *action) {
                 TTGameControls *button = owner;
                 if (!button) return;
                 [NSUserDefaults.standardUserDefaults setObject:v forKey:[button preference:key]];
                 [button apply];
             }];
        a.state = [self percent:key] == v.integerValue ? UIMenuElementStateOn : UIMenuElementStateOff;
        [items addObject:a];
    }
    return [UIMenu menuWithTitle:title image:nil identifier:nil options:UIMenuOptionsSingleSelection children:items];
}
- (NSArray<UIMenuElement *> *)actions {
    __weak TTGameControls *owner = self;
    NSMutableArray *items = [NSMutableArray array];
    UIView<TTRetainedPad> *pad = self.pad;
    if (pad) {
        BOOL legacy = TTLegacyPad(pad);
        if (legacy) {
            UIAction *show = [UIAction actionWithTitle:TTControlText(@"Show touch controls", @"\u663e\u793a\u89e6\u5c4f\u6309\u952e", @"\u986f\u793a\u89f8\u63a7\u6309\u9375") image:[UIImage systemImageNamed:@"gamecontroller"] identifier:nil handler:^(__kindof UIAction *action) {
                TTGameControls *button = owner;
                if (!button) return;
                [NSUserDefaults.standardUserDefaults setBool:button.showsPad forKey:[button preference:@"hidePad"]];
                [button syncVisibility];
            }];
            show.state = self.showsPad ? UIMenuElementStateOn : UIMenuElementStateOff;
            [items addObject:show];
        }
        if (legacy || ([pad respondsToSelector:@selector(padLayout)] && [pad respondsToSelector:@selector(setPadLayout:)])) {
            NSArray *titles = @[@"2D", @"3D", TTControlText(@"Touch only", @"\u7eaf\u89e6\u5c4f\u6a21\u5f0f", @"\u7d14\u89f8\u63a7\u6a21\u5f0f")];
            NSMutableArray *layouts = [NSMutableArray array];
            const char *operation = getenv("DM_OPMODE");
            int modes = operation && !strcmp(operation, "1") ? 2 : 3;
            for (int mode = 0; mode < modes; mode++) {
                UIAction *a = [UIAction actionWithTitle:titles[mode] image:nil identifier:nil handler:^(__kindof UIAction *action) {
                    [owner setMode:mode];
                }];
                a.state = [self mode] == mode ? UIMenuElementStateOn : UIMenuElementStateOff;
                [layouts addObject:a];
            }
            [items addObject:[UIMenu menuWithTitle:@"" image:nil identifier:nil options:UIMenuOptionsDisplayInline children:layouts]];
        } else if ([pad respondsToSelector:@selector(nextLayout)]) {
            [items addObject:[UIAction actionWithTitle:TTControlText(@"Switch touch layout", @"\u5207\u6362\u89e6\u5c4f\u5e03\u5c40", @"\u5207\u63db\u89f8\u63a7\u4f48\u5c40")
                image:[UIImage systemImageNamed:@"gamecontroller"] identifier:nil handler:^(__kindof UIAction *action) { [owner.pad nextLayout]; }]];
        }
        [items addObject:[self choices:TTControlText(@"Button size", @"\u6309\u952e\u5927\u5c0f", @"\u6309\u9375\u5927\u5c0f") key:@"size" values:@[@80,@100,@120]]];
        [items addObject:[self choices:TTControlText(@"Opacity", @"\u900f\u660e\u5ea6", @"\u900f\u660e\u5ea6") key:@"opacity" values:@[@30,@50,@75,@100]]];
    }
    if ([self.game isEqual:@"redalert2"] || [self.game isEqual:@"yurisrevenge"]) {
        [items addObject:[UIAction actionWithTitle:TTControlText(@"Touch gestures", @"\u89e6\u63a7\u624b\u52bf", @"\u89f8\u63a7\u624b\u52e2")
            image:[UIImage systemImageNamed:@"hand.draw"] identifier:nil handler:^(__kindof UIAction *action) {
                UIViewController *vc = owner.window.rootViewController;
                while (vc.presentedViewController) vc = vc.presentedViewController;
                UIAlertController *help = [UIAlertController alertControllerWithTitle:action.title
                    message:TTControlText(@"Tap to click. Drag to select. Tap with two fingers to right-click at their midpoint.",
                        @"\u5355\u6307\u8f7b\u70b9\u6267\u884c\u5de6\u952e\u64cd\u4f5c\uff0c\u62d6\u52a8\u6846\u9009\u3002\u53cc\u6307\u8f7b\u70b9\u5728\u4e24\u6307\u4e2d\u95f4\u6267\u884c\u53f3\u952e\u64cd\u4f5c\u3002",
                        @"\u55ae\u6307\u8f15\u9ede\u57f7\u884c\u5de6\u9375\u64cd\u4f5c\uff0c\u62d6\u52d5\u6846\u9078\u3002\u96d9\u6307\u8f15\u9ede\u5728\u5169\u6307\u4e2d\u9593\u57f7\u884c\u53f3\u9375\u64cd\u4f5c\u3002")
                    preferredStyle:UIAlertControllerStyleAlert];
                [help addAction:[UIAlertAction actionWithTitle:TTControlText(@"Done", @"\u5b8c\u6210", @"\u5b8c\u6210") style:UIAlertActionStyleCancel handler:nil]];
                [vc presentViewController:help animated:YES completion:nil];
            }]];
    }
    if (self.fpsLabel) {
        UIAction *fps = [UIAction actionWithTitle:TTControlText(@"Show FPS", @"\u663e\u793a\u5e27\u7387", @"\u986f\u793a\u5e40\u7387") image:[UIImage systemImageNamed:@"speedometer"]
            identifier:nil handler:^(__kindof UIAction *action) {
                TTGameControls *button = owner;
                if (!button) return;
                [NSUserDefaults.standardUserDefaults setBool:!button.fpsLabel.hidden forKey:[button preference:@"hideFPS"]];
                [button apply];
            }];
        fps.state = self.fpsLabel.hidden ? UIMenuElementStateOff : UIMenuElementStateOn;
        [items addObject:fps];
    }
    [items addObject:[self choices:TTControlText(@"Menu opacity", @"\u9f7f\u8f6e\u900f\u660e\u5ea6", @"\u9f52\u8f2a\u900f\u660e\u5ea6") key:@"gear" values:@[@35,@65,@100]]];
    [items addObject:[UIAction actionWithTitle:TTControlText(@"Reset controls", @"\u6062\u590d\u9ed8\u8ba4\u5e03\u5c40", @"\u6062\u5fa9\u9810\u8a2d\u4f48\u5c40")
        image:[UIImage systemImageNamed:@"arrow.counterclockwise"] identifier:nil handler:^(__kindof UIAction *action) {
            TTGameControls *button = owner;
            if (!button) return;
            for (NSString *field in @[@"size",@"opacity",@"hideFPS",@"gear",@"position",@"hidePad",@"layout"])
                [NSUserDefaults.standardUserDefaults removeObjectForKey:[button preference:field]];
            [button restoreGear];
            if (TTLegacyPad(button.pad)) [button setMode:1];
            [button apply];
        }]];
    return items;
}
- (void)placeAt:(CGPoint)fraction {
    CGRect safe = CGRectInset(self.superview.safeAreaLayoutGuide.layoutFrame, 24, 24);
    if (CGRectIsEmpty(safe)) return;
    self.center = CGPointMake(safe.origin.x + MAX(0, MIN(1, fraction.x)) * safe.size.width,
                              safe.origin.y + MAX(0, MIN(1, fraction.y)) * safe.size.height);
}
- (void)moveGear:(UIPanGestureRecognizer *)pan {
    CGRect safe = CGRectInset(self.superview.safeAreaLayoutGuide.layoutFrame, 24, 24);
    if (CGRectIsEmpty(safe)) return;
    CGPoint p = [pan locationInView:self.superview];
    CGPoint f = CGPointMake((p.x - safe.origin.x) / safe.size.width, (p.y - safe.origin.y) / safe.size.height);
    [self placeAt:f];
    if (pan.state == UIGestureRecognizerStateEnded)
        [NSUserDefaults.standardUserDefaults setObject:NSStringFromCGPoint(f) forKey:[self preference:@"position"]];
}
@end

static UIView *TTFindGameView(UIView *view, BOOL strategy) {
    if (view.hidden) return nil;
    if (strategy ? [view respondsToSelector:NSSelectorFromString(@"raHandleDirectTouch:phase:")]
                 : [NSStringFromClass(view.class) hasSuffix:@"DmGamepad"]) return view;
    for (UIView *child in view.subviews) {
        UIView *result = TTFindGameView(child, strategy);
        if (result) return result;
    }
    return nil;
}

static void TTWatchGameControls(UIViewController *library, NSString *identifier) {
    NSString *title = identifier.lowercaseString;
    if (!title.length || [title hasPrefix:@"import:"]) return;
    __weak UIWindow *original = library.view.window;
    __weak UIWindowScene *scene = original.windowScene;
    __weak UIViewController *shelf = library;
    BOOL strategy = [title isEqual:@"redalert2"] || [title isEqual:@"yurisrevenge"];
    __block unsigned tries = 0;
    NSTimer *timer = [NSTimer timerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *clock) {
        if (++tries > 240) { [clock invalidate]; return; }
        UIWindow *window = original;
        UIView *host = nil, *pad = nil;
        // SDL can replace the initial view controller and window when the
        // movie starts. Attach to the window containing this game's input
        // view, not the splash screen or a keyboard/system window.
        if (strategy) {
            for (UIWindow *candidate in scene.windows) {
                if (candidate.hidden || !TTFindGameView(candidate, YES)) continue;
                host = candidate;
                break;
            }
        } else {
            for (UIWindow *candidate in scene.windows)
                if (candidate.isKeyWindow && !candidate.hidden && candidate.windowLevel == UIWindowLevelNormal) window = candidate;
            UIViewController *root = window.rootViewController;
            if (!root || root == shelf || [shelf.viewIfLoaded isDescendantOfView:root.view]) return;
            host = root.view;
            pad = TTFindGameView(host, NO);
            if (!pad && ![title isEqual:@"gta5"]) return;
        }
        if (!host) return;
        [clock invalidate];
        for (UIView *child in host.subviews) if ([child isKindOfClass:TTGameControls.class]) return;
        // A current pad owns a draggable menu and offers live engine settings.
        if (pad && ![pad respondsToSelector:@selector(nextLayout)]) return;
        TTGameControls *b = [TTGameControls buttonWithType:UIButtonTypeCustom];
        b.game = title;
        b.pad = (UIView<TTRetainedPad> *)pad;
        for (UIView *child in host.subviews)
            if ([child isKindOfClass:UILabel.class] && [((UILabel *)child).text.lowercaseString containsString:@"fps"])
                b.fpsLabel = (UILabel *)child;
        b.frame = CGRectMake(0, 0, 44, 44);
        b.autoresizingMask = UIViewAutoresizingFlexibleLeftMargin | UIViewAutoresizingFlexibleRightMargin | UIViewAutoresizingFlexibleBottomMargin;
        b.backgroundColor = [UIColor colorWithWhite:0.08 alpha:0.55];
        b.layer.cornerRadius = 22;
        b.tintColor = UIColor.whiteColor;
        b.accessibilityLabel = TTControlText(@"Game menu", @"\u6e38\u620f\u83dc\u5355", @"\u904a\u6232\u9078\u55ae");
        [b setImage:[UIImage systemImageNamed:@"gearshape.fill"] forState:UIControlStateNormal];
        __weak TTGameControls *owner = b;
        b.menu = [UIMenu menuWithTitle:TTControlText(@"Touch controls", @"\u89e6\u5c4f\u63a7\u5236", @"\u89f8\u63a7\u63a7\u5236") children:@[
            [UIDeferredMenuElement elementWithUncachedProvider:^(void (^finish)(NSArray<UIMenuElement *> *)) {
                finish([owner actions] ?: @[]);
            }]]];
        b.showsMenuAsPrimaryAction = YES;
        [b addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:b action:@selector(moveGear:)]];
        [host addSubview:b];
        if (strategy) {
            [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *timer) {
                TTGameControls *button = owner;
                if (!button || !TTFindGameView(button.window, YES)) {
                    [button removeFromSuperview];
                    [timer invalidate];
                }
            }];
        }
        [b restoreGear];
        if (TTLegacyPad(pad)) {
            if (class_getInstanceVariable(pad.class, "_swap")) {
                CALayer *swap = [pad valueForKey:@"swap"];
                if ([swap isKindOfClass:CALayer.class]) swap.hidden = YES;
            }
            NSNumber *layout = [NSUserDefaults.standardUserDefaults objectForKey:[b preference:@"layout"]];
            if (layout && b.showsPad) [b setMode:layout.intValue];
            // Re-apply only on a visibility transition, e.g. keyboard
            // reconnect. The timer never retains a game or its window.
            [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *timer) {
                TTGameControls *button = owner;
                if (!button.window || !button.pad) { [timer invalidate]; return; }
                [button syncVisibility];
            }];
        }
        b.padSize = 1;
        [b apply];
    }];
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
}
