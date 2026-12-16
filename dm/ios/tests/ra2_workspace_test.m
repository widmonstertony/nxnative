#import "WorkspaceCheck.h"
#include <assert.h>

// The only directory these fixtures use is created by the Python test.
static void checkEdition(NSString *base, NSString *edition, NSString *ini) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *files = [base stringByAppendingPathComponent:@"EngineFiles"];
    NSString *marker = [base stringByAppendingPathComponent:@"workspace.version"];
    assert([fm createDirectoryAtPath:files withIntermediateDirectories:YES attributes:nil error:NULL]);
    NSString *revision = [@"a" stringByPaddingToLength:64 withString:@"a" startingAtIndex:0];
    NSString *stamp = [NSString stringWithFormat:@"TonTon-RA2-private-workspace-v1\n%@\n%@\n", edition, revision];
    assert([stamp writeToFile:marker atomically:YES encoding:NSUTF8StringEncoding error:NULL]);
    NSMutableArray *rows = [NSMutableArray new];
    NSArray *required = @[@"game.exe", @"gamemd.exe", @"RA2.INI", @"RA2MD.INI"];
    for (unsigned i = 0; i < 20; ++i) {
        NSString *name = i < required.count ? required[i] : [NSString stringWithFormat:@"asset%u", i];
        NSString *path = [files stringByAppendingPathComponent:name];
        NSString *content = [name isEqual:ini] ? @"changed settings" : @"abc";
        assert([content writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:NULL]);
        [rows addObject:@{@"path":name, @"bytes":@3,
                         @"sha256":@"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}];
    }
    assert(matchesWorkspace(base, edition, ini, rows));
    assert(!matchesWorkspace(base, @"wrong", ini, rows));
    assert(!matchesWorkspace(base, edition, @"other.ini", rows));
    assert(!matchesWorkspace(base, edition, ini, [rows arrayByAddingObject:rows[0]]));
    assert(!matchesWorkspace(base, edition, ini, [rows arrayByAddingObject:@{@"path":@"../outside"}]));
    NSString *game = [files stringByAppendingPathComponent:@"game.exe"];
    assert([@"bad" writeToFile:game atomically:YES encoding:NSUTF8StringEncoding error:NULL]);
    assert(!matchesWorkspace(base, edition, ini, rows));
    assert([fm removeItemAtPath:game error:NULL]);
    assert([fm createSymbolicLinkAtPath:game withDestinationPath:@"gamemd.exe" error:NULL]);
    assert(!matchesWorkspace(base, edition, ini, rows));
    assert([[NSString stringWithContentsOfFile:marker encoding:NSUTF8StringEncoding error:NULL] isEqual:stamp]);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        assert(argc == 2);
        NSString *root = @(argv[1]);
        checkEdition([root stringByAppendingPathComponent:@"base"], @"ra2", @"RA2.INI");
        checkEdition([root stringByAppendingPathComponent:@"yr"], @"yr", @"RA2MD.INI");
    }
}
