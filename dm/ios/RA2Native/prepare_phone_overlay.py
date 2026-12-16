"""Generate the native TonTon phone overlays outside all dependency checkouts."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess

import prepare_runtime_overlay as runtime
from prepare_touch_overlay import make_overlay, replace_one

GAME_PIN = '4ecdea4dd12729696d5fe0a4296c49202695bc3e'
SDL = {
    'window': 'cd8f59c7096f158f439a42b9c0fb3711e997672eb5a49ea04cc483430ed011d4',
    'modes': '489d0e6cbc7bd91d06fedc4a95959a06f3c34bebff35b48363b5df0410d2c8e8',
}


def sdl_overlay(source):
    def read(name):
        raw = (source / ('SDL_uikit' + name + '.m')).read_bytes()
        if hashlib.sha256(raw).hexdigest() != SDL[name]:
            raise ValueError('Unexpected SDL UIKit ' + name + ' source')
        return raw.decode()

    modes = replace_one(read('modes'), 'for (UIScreen *uiscreen in [UIScreen screens]) {', '''
        extern UIWindow *TTGameHostWindow(void);
        UIScreen *screen = TTGameHostWindow().windowScene.screen;
        if (!screen) return SDL_SetError("Missing TonTon window scene");
        for (UIScreen *uiscreen in @[screen]) {'''.lstrip())
    window = read('window')
    start = window.index('        uiwindow = [[SDL_uikitwindow alloc] initWithFrame:')
    end = window.index('        if (SetupWindowData(', start)
    window = window[:start] + '''        UIWindow *host = TTGameHostWindow();
        UIWindowScene *scene = host.windowScene;
        if (!scene) return SDL_SetError("Missing TonTon window scene");
        uiwindow = [[SDL_uikitwindow alloc] initWithWindowScene:scene];
        uiwindow.frame = scene.coordinateSpace.bounds;
        uiwindow.windowLevel = host.windowLevel + 1.0;

''' + window[end:]
    interface = '@interface SDL_uikitwindow : UIWindow'
    window = replace_one(window, interface, 'extern UIWindow *TTGameHostWindow(void);\n' + interface)
    setup = '''if (SetupWindowData(_this, window, uiwindow, SDL_TRUE) < 0) {
            return -1;
        }'''
    window = replace_one(window, setup, setup + '''
        [uiwindow makeKeyAndVisible];
        [uiwindow layoutIfNeeded];''')
    return {'SDL_uikitview.m': make_overlay((source / 'SDL_uikitview.m').read_bytes()),
            'SDL_uikitwindow.m': window, 'SDL_uikitmodes.m': modes}


def renderer(text):
    text = replace_one(text, 'static SDL_Rect g_dst;', '''#include "TTViewport.h"
static TTZoom viewZoom = {1, 0, 0};
static SDL_Rect fitRect;
static SDL_Rect g_dst;''')
    text = replace_one(text, 'static void to_game(', '''void TTMapZoom(float ratio, float x, float y) {
    int w, h;
    if (!g_ren || fitRect.w <= 0 || fitRect.h <= 0 || SDL_GetRendererOutputSize(g_ren, &w, &h)) return;
    ttMagnify(&viewZoom, ratio, (x*w - fitRect.x)/fitRect.w, (y*h - fitRect.y)/fitRect.h);
    g_shown_seq = ~0u;
}

static void to_game(''')
    # Share the destination with to_game, but keep the intermediate texture at fit scale.
    anchor = '\n    g_dst.x = (ww - g_dst.w) / 2, g_dst.y = (wh - g_dst.h) / 2;'
    text = replace_one(text, anchor, anchor + '''
    fitRect = g_dst;
    g_dst.x += lroundf(viewZoom.x * fitRect.w);
    g_dst.y += lroundf(viewZoom.y * fitRect.h);
    g_dst.w = lroundf(viewZoom.factor * fitRect.w);
    g_dst.h = lroundf(viewZoom.factor * fitRect.h);''')
    scale = 'int k = g_dst.w / tw < g_dst.h / th ? g_dst.w / tw : g_dst.h / th;'
    text = replace_one(text, scale, scale.replace('g_dst', 'fitRect'))
    start = text.index('    SDL_WarpMouseInWindow(g_win, g_dst.x')
    return text[:start] + '''    int pw, ph, ww, wh;
    if (!g_ren || SDL_GetRendererOutputSize(g_ren, &pw, &ph)) return;
    SDL_GetWindowSize(g_win, &ww, &wh);
    SDL_WarpMouseInWindow(g_win, ttWindowPoint(x, w, g_dst.x, g_dst.w, pw, ww),
                          ttWindowPoint(y, h, g_dst.y, g_dst.h, ph, wh));''' + text[text.index('\n', start):]


def pinned(repo, pin, path):
    return subprocess.check_output(['git', '-C', repo, 'show', pin + ':' + path]).decode()


def prepare(game, toolkit, sdl, output):
    units = sdl_overlay(sdl / 'src/video/uikit')
    main = pinned(game, GAME_PIN, 'src/linux/main.c')
    main = main.replace('pclose(g_ffmpeg);', '(void)0;').replace('popen(cmd, "w")', 'NULL')
    main = main.replace('native macOS', 'native iOS')
    units['main.c'] = replace_one(main, 'const char *game = "game";', '''extern const char *TonTonEngineFiles(void);
    const char *game = TonTonEngineFiles();
    if (!game) return 1;''')
    mods = pinned(game, GAME_PIN, 'src/linux/mods.c')
    start = mods.index('{', mods.index('static void restart_with(')) + 1
    units['mods.c'] = mods[:start] + '\n    (void)name; /* No process restart on iOS. */\n' + mods[mods.index('\n}', start)+1:]
    units['screen.c'] = renderer(pinned(toolkit, runtime.PIN, 'runtime/win32hle/screen.c'))
    runtime.prepare(toolkit, output)
    for name, text in units.items():
        (output / name).write_text(text)
    for name in ('PhoneWindow.m', 'Workspace.m', 'WorkspaceCheck.h', 'TTViewport.h', 'TTGesture.h', 'TouchPointer.h'):
        shutil.copyfile(Path(__file__).with_name(name), output / name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('game', 'toolkit', 'sdl', 'output'):
        parser.add_argument(name, type=Path)
    prepare(**vars(parser.parse_args()))
