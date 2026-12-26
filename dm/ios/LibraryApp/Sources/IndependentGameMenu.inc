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

#ifdef DM_TONTON_LIVE_METAL4
BOOL tt_phone_cover_enabled(void);
void tt_phone_set_cover(BOOL cover);
#endif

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
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
        UIAction *swipe = [UIAction actionWithTitle:@"\u5de6\u4fa7\u6d6e\u52a8\u6447\u6746\uff0c\u53f3\u4fa7\u6ed1\u52a8\u8f6c\u89c6\u89d2"
            image:[UIImage systemImageNamed:@"hand.draw"] identifier:nil handler:^(__kindof UIAction *a) {
                dm_pad_swipe_toggle();
            }];
        swipe.state = dm_pad_swipe() ? UIMenuElementStateOn : UIMenuElementStateOff;
        [controls addObject:swipe];
#endif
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
#ifdef DM_TONTON_LIVE_METAL4
    if (UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPhone) {
        BOOL cover = tt_phone_cover_enabled();
        NSMutableArray *modes = [NSMutableArray array];
        for (int i = 0; i < 2; ++i) {
            BOOL fill = i == 0;
            UIAction *mode = [UIAction actionWithTitle:fill ? @"\u7B49\u6BD4\u94FA\u6EE1" : @"\u5B8C\u6574\u753B\u9762"
                image:nil identifier:nil handler:^(__kindof UIAction *action) {
                    (void)action;
                    tt_phone_set_cover(fill);
                }];
            mode.state = cover == fill ? UIMenuElementStateOn : UIMenuElementStateOff;
            [modes addObject:mode];
        }
        [gfx addObject:[UIMenu menuWithTitle:@"\u753B\u9762\u9002\u914D" image:[UIImage systemImageNamed:@"aspectratio"]
            identifier:nil options:UIMenuOptionsSingleSelection children:modes]];
    }
    BOOL upOn = mtl_get_present_upscale() != 0;
    UIAction *upAct = [UIAction actionWithTitle:@"MetalFX \u8D85\u5206" image:[UIImage systemImageNamed:@"sparkles"] identifier:nil
                                        handler:^(__kindof UIAction *s) {
        (void)s;
        const char *nv = upOn ? "0" : "metalfx";

        dm_setting_live("DM_PRESENT_UPSCALE", nv);
    }];
    upAct.state = upOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    if (!dm_setting_live("DM_PRESENT_UPSCALE",NULL)) { upAct.attributes=UIMenuElementAttributesDisabled; upAct.subtitle=@"\u672C\u8BBE\u5907\u6682\u4E0D\u652F\u6301"; }
    else upAct.subtitle=@"\u8F93\u51FA\u5927\u4E8E\u6E32\u67D3\u5C3A\u5BF8\u65F6\u751F\u6548";
    [gfx addObject:upAct];

    BOOL fgOn = dm_setting_live("DM_FRAMEGEN",NULL) && mtl_get_framegen() != 0;
    UIAction *fgAct = [UIAction actionWithTitle:@"\u5E27\u751F\u6210 (30\u219260 fps)" image:[UIImage systemImageNamed:@"bolt.fill"] identifier:nil
                                        handler:^(__kindof UIAction *s) {
        (void)s;
        const char *nv = fgOn ? "0" : "1";

        dm_setting_live("DM_FRAMEGEN", nv);
    }];
    fgAct.state = fgOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    if (!dm_setting_live("DM_FRAMEGEN",NULL)) { fgAct.attributes=UIMenuElementAttributesDisabled; fgAct.subtitle=@"\u9700\u8981\u652F\u6301\u63D2\u5E27\u7684\u6E32\u67D3\u8DEF\u5F84\u3001Metal 4 \u548C\u663E\u793A\u540C\u6B65"; }
    else fgAct.subtitle=@"30 \u5E27\u753B\u9762\u9002\u7528\uFF0C\u4E0D\u6539\u53D8\u6E38\u620F\u901F\u5EA6";
    [gfx addObject:fgAct];

#else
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
#ifdef DM_CLASSIC_FRAMEGEN
    UIAction *fgAct = [UIAction actionWithTitle:@"帧生成" image:[UIImage systemImageNamed:@"bolt.fill"] identifier:nil
#else
    UIAction *fgAct = [UIAction actionWithTitle:@"\u5E27\u751F\u6210 (30\u219260 fps)" image:[UIImage systemImageNamed:@"bolt.fill"] identifier:nil
#endif
                                        handler:^(__kindof UIAction *s) {
        (void)s;
        const char *nv = fgOn ? "0" : "1";
#if !defined(DM_ZA_RETAINED_202_INPUTS) && !defined(DM_CLASSIC_FRAMEGEN)
        setenv("DM_FRAMEGEN", nv, 1);
#endif
        dm_setting_live("DM_FRAMEGEN", nv);
    }];
    fgAct.state = fgOn ? UIMenuElementStateOn : UIMenuElementStateOff;
    if (!dm_setting_live("DM_FRAMEGEN", NULL)) {
        fgAct.attributes = UIMenuElementAttributesDisabled;
        fgAct.subtitle = @"当前渲染器不支持插帧";
    }
#if defined(DM_CLASSIC_FRAMEGEN)
    else fgAct.subtitle = @"随游戏和屏幕刷新率自动调整";
#elif defined(DM_ZA_RETAINED_202_INPUTS)
    else fgAct.subtitle = fgOn ? @"关闭后恢复原游戏帧率" : @"游戏 30 帧，显示 60 帧";
#endif
    [gfx addObject:fgAct];

#endif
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
#ifdef DM_TONTON_LIVE_METAL4
    if (quit.children.count == 1 && [quit.children.firstObject isKindOfClass:UIAction.class]) {
        UIAction *action = [(UIAction *)quit.children.firstObject copy];
        action.title = @"\u9000\u51FA\u6E38\u620F\uFF0C\u8FD4\u56DE\u6E38\u620F\u5323";
        action.image = [UIImage systemImageNamed:@"rectangle.portrait.and.arrow.right"];
        quit = [quit menuByReplacingChildren:@[action]];
    }
#endif
    if (quit) [items addObject:quit];
    return items;
}

void *dm_game_menu(void) {
    UIDeferredMenuElement *deferred = [UIDeferredMenuElement elementWithUncachedProvider:^(void (^completion)(NSArray<UIMenuElement *> *)) {
        completion(tonton_game_menu_items());
    }];
    return (__bridge_retained void *)[UIMenu menuWithTitle:@"" children:@[deferred]];
}
