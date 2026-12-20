// File-backed fake CloudKit, no account or entitlement needed.
#import <Foundation/Foundation.h>
#import "TonTonNativeCloud.m"

static NSString *db;
static int writes, offline, reject, tests;
#define CHECK(t)                                                                                                 \
    do {                                                                                                         \
        tests++;                                                                                                 \
        if (!(t)) {                                                                                              \
            fprintf(stderr, "failed line %d: %s\n", __LINE__, #t);                                               \
            exit(1);                                                                                             \
        }                                                                                                        \
    } while (0)
int front_cloudkit_configured(void) { return 1; }
int front_cloudkit_account(char s[33]) {
    strcpy(s, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    return !offline;
}
static NSString *dest(const char *path) {
    return [db stringByAppendingPathComponent:[@(path) componentsSeparatedByString:@"/"][2]];
}
int front_cloudkit_fetch(const char *path, const char *local) {
    if (![NSFileManager.defaultManager fileExistsAtPath:dest(path)])
        return 0;
    return [NSFileManager.defaultManager copyItemAtPath:dest(path) toPath:@(local) error:NULL] ? 1 : -1;
}
int front_cloudkit_store(const char *local, const char *path, const char *expected) {
    if (reject)
        return 0;
    NSString *file = dest(path);
    if ([NSFileManager.defaultManager fileExistsAtPath:file]) {
        ss_meta m;
        if (ss_read(file.fileSystemRepresentation, NULL, &m) || strcmp(m.hash, expected))
            return 0;
    } else if (*expected)
        return 0;
    writes++;
    return [[NSData dataWithContentsOfFile:@(local)] writeToFile:file atomically:YES];
}
static NSString *readStr(NSString *p) {
    return [NSString stringWithContentsOfFile:p encoding:NSUTF8StringEncoding error:NULL];
}
static void put(NSString *p, NSString *s) {
    CHECK([s writeToFile:p atomically:YES encoding:NSUTF8StringEncoding error:NULL]);
}
int main(void) {
    @autoreleasepool {
        db = [NSTemporaryDirectory().stringByResolvingSymlinksInPath
            stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        NSFileManager *fm = NSFileManager.defaultManager;
        for (NSString *title in @[ @"redalert2", @"yurisrevenge", @"gta5" ]) {
            NSString *root = [db stringByAppendingPathComponent:title];
            NSString *one = [root stringByAppendingPathComponent:@"Air"],
                     *two = [root stringByAppendingPathComponent:@"Duo"];
            NSString *a = [one stringByAppendingString:@"-state"], *b = [two stringByAppendingString:@"-state"];
            NSString *slot = [title isEqual:@"gta5"] ? @"SGTA50000" : @"My Mission.SAV";
            for (NSString *dir in @[ one, two ])
                CHECK([fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:NULL]);
            NSString *f = [one stringByAppendingPathComponent:slot],
                     *g = [two stringByAppendingPathComponent:slot];
            put(f, @"progress A");
            put([one stringByAppendingPathComponent:@"RA2.INI"], @"settings");
            CHECK(runTransfer(title, one, a, YES));
            CHECK(runTransfer(title, two, b, YES));
            CHECK([readStr(g) isEqual:@"progress A"]);
            CHECK(![fm fileExistsAtPath:[two stringByAppendingPathComponent:@"RA2.INI"]]);
            put(f, @"progress B");
            CHECK(runTransfer(title, one, a, NO));
            CHECK(runTransfer(title, two, b, YES));
            CHECK([readStr(g) isEqual:@"progress B"]);
            CHECK([[[fm contentsOfDirectoryAtPath:b error:NULL]
                      filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"SELF ENDSWITH '.dmsync'"]]
                      count] == 1);
            put(g, @"progress C");
            put(f, @"different");
            offline = 1;
            CHECK(!runTransfer(title, one, a, YES));
            offline = 0;
            reject = 1;
            CHECK(!runTransfer(title, two, b, NO));
            reject = 0;
            CHECK(runTransfer(title, two, b, NO));
            int w = writes;
            CHECK(!runTransfer(title, one, a, YES));
            CHECK(!runTransfer(title, one, a, NO));
            CHECK(w == writes);
            CHECK([readStr(f) isEqual:@"different"]);
            CHECK([readStr(g) isEqual:@"progress C"]);
            NSString *foreign = [a stringByAppendingString:@"-first"];
            CHECK(!runTransfer(title, one, foreign, YES));
            CHECK([readStr(f) isEqual:@"different"]);
            CHECK(w == writes);
            CHECK([fm createSymbolicLinkAtPath:[two stringByAppendingPathComponent:[title isEqual:@"gta5"]
                                                                                       ? @"SGTA50001"
                                                                                       : @"other.sav"]
                           withDestinationPath:f
                                         error:NULL]);
            CHECK(!runTransfer(title, two, b, YES));
        }
        CHECK(!runTransfer(@"unknown", db, db, YES));
        CHECK([fm removeItemAtPath:db error:NULL]);
        printf("native %d checks OK\n", tests);
    }
}
