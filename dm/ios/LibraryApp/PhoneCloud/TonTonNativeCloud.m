#import "TonTonNativeCloud.h"
#import "save_sync.h"
#include <sys/stat.h>
#include <stdio.h>
#include <unistd.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#endif

// Stable non-Switch record names in the existing TonTonSaveV1 namespace.
// A native engine's working directory also contains retail assets, settings
// and logs. Only regular game slots can enter or leave the private snapshot.
static NSString *nativeID(NSString *game) {
    return @{
        @"redalert2" : @"54544E5241320001",
        @"yurisrevenge" : @"54544E5241320002",
        @"gta5" : @"54544E4754413501"
    }[game];
}
static BOOL slotName(NSString *game, NSString *name) {
    NSString *pattern = [game isEqual:@"gta5"] ? @"^SGTA5[0-9]{4}([.][bB][aA][kK])?$"
                                               : @"^[^/.:\\\\\\r\\n]{1,180}[.][sS][aA][vV]$";
    return
        [name rangeOfString:pattern options:NSRegularExpressionSearch].length == name.length && name.length > 0;
}
static BOOL realDirectory(NSString *path) {
    struct stat st;
    return lstat(path.fileSystemRepresentation, &st) == 0 && S_ISDIR(st.st_mode) &&
           [path.stringByStandardizingPath
               isEqual:path.stringByResolvingSymlinksInPath.stringByStandardizingPath];
}
static NSDictionary *slots(NSString *game, NSString *dir, BOOL strict) {
    if (!realDirectory(dir))
        return nil;
    NSArray *names = [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:nil];
    if (!names)
        return nil;
    NSMutableDictionary *entries = [NSMutableDictionary dictionary];
    NSMutableSet *seen = [NSMutableSet set];
    for (NSString *name in names) {
        if (!slotName(game, name)) {
            if (strict)
                return nil;
            continue;
        }
        if ([seen containsObject:name.lowercaseString])
            return nil;
        [seen addObject:name.lowercaseString];
        NSString *file = [dir stringByAppendingPathComponent:name];
        struct stat s;
        if (lstat(file.fileSystemRepresentation, &s) || !S_ISREG(s.st_mode) || s.st_nlink != 1 || s.st_size <= 0)
            return nil;
        entries[name] = @[
            @(s.st_ino), @(s.st_size), @(s.st_mtimespec.tv_sec), @(s.st_mtimespec.tv_nsec),
            @(s.st_ctimespec.tv_sec), @(s.st_ctimespec.tv_nsec)
        ];
    }
    return entries;
}
static BOOL containsAll(NSDictionary *outer, NSDictionary *inner) {
    for (NSString *key in inner)
        if (!outer[key])
            return NO;
    return YES;
}
static BOOL transfer(NSString *game, NSString *dir, NSString *state, NSString *work, BOOL before) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *tid = nativeID(game);
    NSDictionary *original = slots(game, dir, NO);
    char account[33] = {0};
    if (!tid || !original || !front_cloudkit_configured() || !front_cloudkit_account(account))
        return NO;
    NSString *cloud = [NSString stringWithFormat:@"cksave/%s/%@/save.dmsync", account, tid];
    NSString *base =
        [state stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-%s.base", tid, account]];
    NSString *known = [NSString stringWithContentsOfFile:base encoding:NSUTF8StringEncoding error:nil];
    if (!known && [fm fileExistsAtPath:base])
        return NO;
    if (known && known.length != SS_HASH)
        return NO;
    NSString *local = [work stringByAppendingPathComponent:@"save"];
    NSString *packed = [work stringByAppendingPathComponent:@"local.dmsync"];
    if (![fm createDirectoryAtPath:local withIntermediateDirectories:NO attributes:nil error:nil])
        return NO;
    for (NSString *file in original) {
        if (![fm copyItemAtPath:[dir stringByAppendingPathComponent:file]
                         toPath:[local stringByAppendingPathComponent:file]
                          error:nil])
            return NO;
    }
    if (![original isEqual:slots(game, dir, NO)])
        return NO;
    ss_meta mine = {0}, other = {0};
    if (ss_pack(local.fileSystemRepresentation, tid.UTF8String, packed.fileSystemRepresentation, &mine))
        return NO;
    if (!before && (!mine.files || [known isEqual:@(mine.hash)]))
        return YES;
    NSString *remote = [work stringByAppendingPathComponent:@"remote.dmsync"];
    int got = front_cloudkit_fetch(cloud.UTF8String, remote.fileSystemRepresentation);
    if (got < 0)
        return NO;
    NSString *incoming = [work stringByAppendingPathComponent:@"incoming"];
    NSString *incomingSave = [incoming stringByAppendingPathComponent:@"save"];
    NSDictionary *theirs = @{};
    if (got) {
        if (![fm createDirectoryAtPath:incoming withIntermediateDirectories:NO attributes:nil error:nil] ||
            ss_read(remote.fileSystemRepresentation, incoming.fileSystemRepresentation, &other) ||
            ![tid isEqual:@(other.title)] || !other.files)
            return NO;
        theirs = slots(game, incomingSave, YES);
        if (!theirs.count || theirs.count != other.files)
            return NO;
    }
    if (![original isEqual:slots(game, dir, NO)])
        return NO;
    int both = 0;
    ss_way way = ss_decide(mine.hash, known.UTF8String ?: "", other.hash, mine.saved, other.saved, 1, &both);
    NSString *hash = @(mine.hash);
    if (way == SS_ASK)
        return NO;
    if (way == SS_PUSH) {
        if (!containsAll(original, theirs) ||
            !front_cloudkit_store(packed.fileSystemRepresentation, cloud.UTF8String, other.hash))
            return NO;
    } else if (way == SS_PULL) {
        if (!before || !containsAll(theirs, original))
            return NO;
        // Keep a complete immutable snapshot before replacing any previously
        // synchronized slot. No delete propagation, even from a valid record.
        if (original.count) {
            NSString *backup =
                [state stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-%@.dmsync", tid,
                                                                                 NSUUID.UUID.UUIDString]];
            if (![fm copyItemAtPath:packed toPath:backup error:nil])
                return NO;
        }
        for (NSString *file in theirs) {
            NSString *src = [incomingSave stringByAppendingPathComponent:file],
                     *dest = [dir stringByAppendingPathComponent:file];
            if (original[file]) {
                if (![original[file] isEqual:slots(game, dir, NO)[file]])
                    return NO;
                if (renamex_np(src.fileSystemRepresentation, dest.fileSystemRepresentation, RENAME_SWAP))
                    return NO;
            } else if (renamex_np(src.fileSystemRepresentation, dest.fileSystemRepresentation, RENAME_EXCL))
                return NO;
        }
        hash = @(other.hash);
    }
    return !hash.length || [hash writeToFile:base atomically:YES encoding:NSUTF8StringEncoding error:nil];
}
static BOOL runTransfer(NSString *game, NSString *directory, NSString *state, BOOL before) {
    NSFileManager *fm = NSFileManager.defaultManager;
    if (!nativeID(game) ||
        ![fm createDirectoryAtPath:state withIntermediateDirectories:YES attributes:nil error:nil] ||
        !realDirectory(state))
        return NO;
    NSString *work = [state stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    if (![fm createDirectoryAtPath:work withIntermediateDirectories:NO attributes:nil error:nil])
        return NO;
    BOOL ok = transfer(game, directory, state, work, before);
    [fm removeItemAtPath:work error:nil];
    return ok;
}
#if TARGET_OS_IOS
static dispatch_queue_t queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
      q = dispatch_queue_create("com.tonytan.native.cloud", DISPATCH_QUEUE_SERIAL);
    });
    return q;
}
static NSString *currentGame, *currentDir;
static NSString *stateDir(void) {
    return [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject
        stringByAppendingPathComponent:@"TonTonNativeSync"];
}
static void syncNow(NSString *game, NSString *path, BOOL before, dispatch_block_t ready) {
    if (!runTransfer(game, path, stateDir(), before))
        NSLog(@"[TonTon] %@ 云存档暂未同步，保留现有进度", game);
    if (ready)
        dispatch_async(dispatch_get_main_queue(), ready);
}
void TTNativeCloudBegin(NSString *game, NSString *directory, dispatch_block_t ready) {
    if (!nativeID(game) || !directory.length || !front_cloudkit_configured()) {
        ready();
        return;
    }
    dispatch_async(queue(), ^{
      syncNow(game, directory, YES, ^{
        currentGame = game;
        currentDir = directory;
        ready();
      });
    });
}
void TTNativeCloudBackground(void) {
    if (!currentGame)
        return;
    NSString *game = currentGame, *dir = currentDir;
    UIApplication *app = UIApplication.sharedApplication;
    __block UIBackgroundTaskIdentifier task = UIBackgroundTaskInvalid;
    void (^finish)(void) = ^{
      if (task != UIBackgroundTaskInvalid) {
          [app endBackgroundTask:task];
          task = UIBackgroundTaskInvalid;
      }
    };
    task = [app beginBackgroundTaskWithName:@"TonTon 云存档" expirationHandler:finish];
    dispatch_async(queue(), ^{
      syncNow(game, dir, NO, finish);
    });
}
void TTNativeCloudEnd(void) {
    TTNativeCloudBackground();
    currentGame = nil;
    currentDir = nil;
}
#endif
