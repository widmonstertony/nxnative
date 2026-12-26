#pragma once
#import <Foundation/Foundation.h>
#include "home_quit.h"

// The shell resolves the global preference and any per-game override into DM_LANG.
// Keep the five iOS fields in home_quit.h order. A launcher may override individual lines.
static inline NSString *dm_quit_language(NSString *language) {
    NSString *tag = [language.lowercaseString stringByReplacingOccurrencesOfString:@"_" withString:@"-"];
    NSString *lang = [tag componentsSeparatedByString:@"-"].firstObject;
    if ([lang isEqual:@"zh"]) {
        NSArray *parts = [tag componentsSeparatedByString:@"-"];
        if ([parts containsObject:@"hant"] ||
            (![parts containsObject:@"hans"] && ([parts containsObject:@"tw"] ||
             [parts containsObject:@"hk"] || [parts containsObject:@"mo"]))) lang = @"zh-Hant";
    }
    return lang ?: @"en";
}
static inline NSString *dm_quit_current_language(void) {
    const char *language = getenv("DM_LANG");
    return language && *language && strcmp(language, "auto") ? @(language) : NSLocale.preferredLanguages.firstObject;
}
static inline NSArray<NSString *> *dm_quit_words(NSString *language, NSString *overrides) {
    NSString *lang = dm_quit_language(language);
    static NSDictionary<NSString *, NSArray<NSString *> *> *translations;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        translations = @{
            @"en": @[@"Keep holding to quit", @"Quit game?", @"Unsaved progress will be lost.", @"Quit", @"Cancel"],
            @"zh": @[@"\u7EE7\u7EED\u6309\u4F4F\u5373\u53EF\u9000\u51FA", @"\u9000\u51FA\u6E38\u620F\uFF1F", @"\u672A\u4FDD\u5B58\u7684\u8FDB\u5EA6\u5C06\u4F1A\u4E22\u5931\u3002", @"\u9000\u51FA", @"\u53D6\u6D88"],
            @"zh-Hant": @[@"\u7E7C\u7E8C\u6309\u4F4F\u5373\u53EF\u9000\u51FA", @"\u9000\u51FA\u904A\u6232\uFF1F", @"\u672A\u5132\u5B58\u7684\u9032\u5EA6\u5C07\u6703\u907A\u5931\u3002", @"\u9000\u51FA", @"\u53D6\u6D88"],
            @"ja": @[@"\u9577\u62BC\u3057\u3067\u7D42\u4E86", @"\u30B2\u30FC\u30E0\u3092\u7D42\u4E86\u3057\u307E\u3059\u304B\uFF1F", @"\u4FDD\u5B58\u3057\u3066\u3044\u306A\u3044\u9032\u884C\u72B6\u6CC1\u306F\u5931\u308F\u308C\u307E\u3059\u3002", @"\u7D42\u4E86", @"\u30AD\u30E3\u30F3\u30BB\u30EB"],
            @"ko": @[@"길게 눌러 종료", @"게임을 종료할까요?", @"저장하지 않은 진행 상황은 사라집니다.", @"종료", @"취소"],
            @"fr": @[@"Maintenez pour quitter", @"Quitter le jeu ?", @"La progression non sauvegardée sera perdue.", @"Quitter", @"Annuler"],
            @"de": @[@"Zum Beenden gedrückt halten", @"Spiel beenden?", @"Nicht gespeicherter Fortschritt geht verloren.", @"Beenden", @"Abbrechen"],
            @"es": @[@"Mantén pulsado para salir", @"¿Salir del juego?", @"Se perderá el progreso que no hayas guardado.", @"Salir", @"Cancelar"],
            @"it": @[@"Tieni premuto per uscire", @"Uscire dal gioco?", @"I progressi non salvati andranno persi.", @"Esci", @"Annulla"],
            @"nl": @[@"Houd ingedrukt om te stoppen", @"Spel afsluiten?", @"Niet-opgeslagen voortgang gaat verloren.", @"Afsluiten", @"Annuleren"],
            @"pt": @[@"Mantenha pressionado para sair", @"Sair do jogo?", @"O progresso não salvo será perdido.", @"Sair", @"Cancelar"],
            @"ru": @[@"Удерживайте для выхода", @"Выйти из игры?", @"Несохранённый прогресс будет потерян.", @"Выйти", @"Отмена"],
            @"pl": @[@"Przytrzymaj, aby wyjść", @"Zakończyć grę?", @"Niezapisane postępy zostaną utracone.", @"Zakończ", @"Anuluj"],
            @"th": @[@"กดค้างไว้เพื่อออก", @"ออกจากเกมหรือไม่?", @"ความคืบหน้าที่ยังไม่ได้บันทึกจะหายไป", @"ออก", @"ยกเลิก"],
            @"sv": @[@"Håll ned för att avsluta", @"Avsluta spelet?", @"Osparade framsteg går förlorade.", @"Avsluta", @"Avbryt"],
        };
    });
    NSArray *defaults = translations[lang] ?: translations[@"en"];
    if (!overrides.length) return defaults;
    NSArray *lines = [[overrides stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"] componentsSeparatedByString:@"\n"];
    NSMutableArray *words = [defaults mutableCopy];
    for (NSUInteger i = 0; i < MIN(words.count, lines.count); i++) {
        NSString *line = [lines[i] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (line.length) words[i] = line;
    }
    return words;
}

static inline NSArray<NSString *> *dm_current_quit_words(void) {
    const char *lines = getenv("DM_HOME_QUIT_TEXT");
    return dm_quit_words(dm_quit_current_language(), lines ? @(lines) : nil);
}

static inline NSString *dm_quit_menu_title(NSArray<NSString *> *words) {
    // GameMenuText.quitGame is the optional seventh menu line. Older launchers
    // keep the localized prompt's title, including any per-game override.
    const char *raw = getenv("DM_GAME_MENU_TEXT");
    if (raw && *raw) {
        NSString *payload = [NSString stringWithUTF8String:raw];
        NSArray<NSString *> *lines = [[payload stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"] componentsSeparatedByString:@"\n"];
        if (lines.count > 6) {
            NSString *label = [lines[6] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
            if (label.length) return label;
        }
    }
    NSString *title = words[HQ_TEXT_TITLE];
    if ([title isEqual:@"\u30B2\u30FC\u30E0\u3092\u7D42\u4E86\u3057\u307E\u3059\u304B\uFF1F"]) return @"\u30B2\u30FC\u30E0\u3092\u7D42\u4E86";
    if ([title isEqual:@"게임을 종료할까요?"]) return @"게임 종료";
    if ([title isEqual:@"ออกจากเกมหรือไม่?"]) return @"ออกจากเกม";
    return [words[HQ_TEXT_TITLE] stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"¿?\uFF1F  "]];
}

enum { DM_RETURNING, DM_RETURN_RETRY, DM_RETURN_FAILED };
static inline NSString *dm_shelf_status(int state) {
    NSString *lang = dm_quit_language(dm_quit_current_language());
    static NSDictionary<NSString *, NSArray<NSString *> *> *messages;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        messages = @{
            @"en": @[@"Returning to TonTon…", @"Cannot quit yet. Please try again.", @"The game could not finish closing."],
            @"zh": @[@"\u6B63\u5728\u8FD4\u56DE TonTon \u6E38\u620F\u5323…", @"\u6682\u65F6\u65E0\u6CD5\u9000\u51FA\u6E38\u620F\uFF0C\u8BF7\u7A0D\u540E\u91CD\u8BD5\u3002", @"\u6E38\u620F\u672A\u5B8C\u6210\u9000\u51FA\uFF0C\u6682\u65F6\u65E0\u6CD5\u5207\u6362\u3002"],
            @"zh-Hant": @[@"\u6B63\u5728\u8FD4\u56DE TonTon \u904A\u6232\u5323…", @"\u66AB\u6642\u7121\u6CD5\u9000\u51FA\u904A\u6232\uFF0C\u8ACB\u7A0D\u5F8C\u91CD\u8A66\u3002", @"\u904A\u6232\u5C1A\u672A\u5B8C\u6210\u9000\u51FA\uFF0C\u66AB\u6642\u7121\u6CD5\u5207\u63DB\u3002"],
            @"ja": @[@"TonTon \u306B\u623B\u3063\u3066\u3044\u307E\u3059…", @"\u4ECA\u306F\u7D42\u4E86\u3067\u304D\u307E\u305B\u3093\u3002\u3082\u3046\u4E00\u5EA6\u304A\u8A66\u3057\u304F\u3060\u3055\u3044\u3002", @"\u30B2\u30FC\u30E0\u3092\u7D42\u4E86\u3067\u304D\u307E\u305B\u3093\u3067\u3057\u305F\u3002"],
            @"ko": @[@"TonTon으로 돌아가는 중…", @"지금은 종료할 수 없습니다. 다시 시도하세요.", @"게임을 종료하지 못했습니다."],
            @"fr": @[@"Retour à TonTon…", @"Impossible de quitter pour le moment. Réessayez.", @"Le jeu n’a pas pu se fermer."],
            @"de": @[@"Zurück zu TonTon…", @"Beenden derzeit nicht möglich. Erneut versuchen.", @"Das Spiel konnte nicht beendet werden."],
            @"es": @[@"Volviendo a TonTon…", @"No puedes salir ahora. Vuelve a intentarlo.", @"No se pudo cerrar el juego."],
            @"it": @[@"Ritorno a TonTon…", @"Impossibile uscire ora. Riprova.", @"Impossibile chiudere il gioco."],
            @"nl": @[@"Terug naar TonTon…", @"Je kunt nu niet afsluiten. Probeer het opnieuw.", @"Het spel kon niet worden afgesloten."],
            @"pt": @[@"Voltando ao TonTon…", @"Não dá para sair agora. Tente novamente.", @"Não foi possível fechar o jogo."],
            @"ru": @[@"Возврат в TonTon…", @"Сейчас выйти нельзя. Повторите попытку.", @"Не удалось закрыть игру."],
            @"pl": @[@"Powrót do TonTon…", @"Nie można teraz wyjść. Spróbuj ponownie.", @"Nie udało się zamknąć gry."],
            @"th": @[@"กำลังกลับไปที่ TonTon…", @"ยังออกไม่ได้ โปรดลองอีกครั้ง", @"ไม่สามารถปิดเกมได้"],
            @"sv": @[@"Återgår till TonTon…", @"Det går inte att avsluta just nu. Försök igen.", @"Det gick inte att avsluta spelet."],
        };
    });
    return (messages[lang] ?: messages[@"en"])[state];
}
