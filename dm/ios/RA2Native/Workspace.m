#import "WorkspaceCheck.h"
#import "IOSPlatform.h"
#include "recomp_target.h"

static NSString *workspace;
const char *TonTonEngineFiles(void) {
    return workspace.fileSystemRepresentation;
}

static int fail(char *error, size_t cap, NSString *message) {
    if (error && cap) snprintf(error, cap, "%s", message.UTF8String);
    return 0;
}

// The launcher authenticates the framework, revision and seed before calling this entry.
int TonTonRedAlertPrepareFiles(const char *root, const char *user, const char *edition,
                               const char *rev, char *err, size_t cap) {
    @autoreleasepool {
#ifdef RA2_TARGET_GAME
        NSString *code = @"ra2", *identifier = @"redalert2";
#else
        NSString *code = @"yr", *identifier = @"yurisrevenge";
#endif
        if (!root || !user || !edition || !rev || ![code isEqual:@(edition)] || strlen(rev) != 64)
            return fail(err, cap, @"红警版本不匹配");
        NSBundle *bundle = NSBundle.mainBundle;
        NSString *doc = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
        NSString *expected = [doc stringByAppendingPathComponent:
            [NSString stringWithFormat:@"Games/%@/UserData", identifier]];
        NSString *retail = [bundle.resourcePath stringByAppendingPathComponent:@"NativeRetail"];
        BOOL retained = [[bundle.resourcePath stringByAppendingPathComponent:@"NativeWorkspaceOnly"] isEqual:@(root)];
        if (![expected isEqual:@(user)] || (!retained && ![retail isEqual:@(root)]) ||
            ![expected.stringByResolvingSymlinksInPath isEqual:[doc.stringByResolvingSymlinksInPath
                stringByAppendingPathComponent:[NSString stringWithFormat:@"Games/%@/UserData", identifier]]])
            return fail(err, cap, @"游戏目录不匹配");
        NSString *manifest = [bundle.resourcePath stringByAppendingPathComponent:@"NativeRetailManifest.json"];
        NSData *data = [NSData dataWithContentsOfFile:manifest];
        NSDictionary *index = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL] : nil;
        if (![index isKindOfClass:NSDictionary.class] || ![index[@"format"] isEqual:@"TonTon-native-retail-v1"] ||
            ![index[@"files"] isKindOfClass:NSArray.class] || [index[@"files"] count] < 20 ||
            ![[bundle objectForInfoDictionaryKey:@"TonTonNativeRetailRevision"] isEqual:@(rev)])
            return fail(err, cap, @"资源清单不匹配");

        if (!ra2_ios_set_user_directory(user, err, cap)) return 0;
        NSFileManager *fm = NSFileManager.defaultManager;
        NSString *dest = [expected stringByAppendingPathComponent:[@"ra2-native-" stringByAppendingString:code]];
        NSString *engine = [dest stringByAppendingPathComponent:@"EngineFiles"];
        if (retained || [fm fileExistsAtPath:dest]) {
            if (!matchesWorkspace(dest, code, @RA2_INI_NAME, index[@"files"]))
                return fail(err, cap, @"原有游戏资源不完整或版本不符，已保留原有目录");
        } else {
            // Only provision a missing directory from the verified full bundle.
            NSString *tmp = [expected stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
            NSString *copy = [tmp stringByAppendingPathComponent:@"EngineFiles"];
            NSString *marker = [NSString stringWithFormat:@"TonTon-RA2-private-workspace-v1\n%@\n%s\n", code, rev];
            NSError *error = nil;
            if (![fm createDirectoryAtPath:tmp withIntermediateDirectories:NO attributes:nil error:&error])
                return fail(err, cap, error.localizedDescription);
            if (![fm copyItemAtPath:retail toPath:copy error:&error] ||
                ![fm setAttributes:@{NSFilePosixPermissions:@0700} ofItemAtPath:copy error:&error] ||
                ![fm setAttributes:@{NSFilePosixPermissions:@0600}
                      ofItemAtPath:[copy stringByAppendingPathComponent:@RA2_INI_NAME] error:&error] ||
                ![marker writeToFile:[tmp stringByAppendingPathComponent:@"workspace.version"]
                          atomically:YES encoding:NSUTF8StringEncoding error:&error] ||
                ![fm moveItemAtPath:tmp toPath:dest error:&error]) {
                [fm removeItemAtPath:tmp error:NULL];
                return fail(err, cap, error.localizedDescription);
            }
        }
        if (!isKindAt(engine, S_IFDIR) || !isKindAt([engine stringByAppendingPathComponent:@RA2_EXE_NAME], S_IFREG))
            return fail(err, cap, @"原有游戏目录不可用");
        workspace = [engine copy];
        return 1;
    }
}
