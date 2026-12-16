#pragma once
#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static BOOL isKindAt(NSString *path, int kind) {
    struct stat st;
    return !lstat(path.fileSystemRepresentation, &st) && (st.st_mode & S_IFMT) == kind;
}

static BOOL matchesFile(NSString *path, NSDictionary *row) {
    if (![row[@"bytes"] isKindOfClass:NSNumber.class]) return NO;
    int fd = open(path.fileSystemRepresentation, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NO;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size != [row[@"bytes"] longLongValue]) {
        close(fd);
        return NO;
    }
    unsigned char buf[64*1024], hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) CC_SHA256_Update(&ctx, buf, (CC_LONG)n);
    close(fd);
    if (n < 0) return NO;
    CC_SHA256_Final(hash, &ctx);
    NSMutableString *hex = [NSMutableString new];
    for (size_t i = 0; i < sizeof hash; i++) [hex appendFormat:@"%02x", hash[i]];
    return [hex isEqual:row[@"sha256"]];
}

// Manifest serialization can change. Verify only the signed list of retail files,
// never enumerate the user's directory or rewrite its existing revision marker.
static BOOL matchesWorkspace(NSString *base, NSString *edition, NSString *config, NSArray *rows) {
    NSString *marker = [base stringByAppendingPathComponent:@"workspace.version"];
    NSString *files = [base stringByAppendingPathComponent:@"EngineFiles"];
    if (!isKindAt(base, S_IFDIR) || !isKindAt(marker, S_IFREG) || !isKindAt(files, S_IFDIR) ||
        ![rows isKindOfClass:NSArray.class] || rows.count < 20) return NO;
    NSString *stamp = [NSString stringWithContentsOfFile:marker encoding:NSUTF8StringEncoding error:NULL];
    NSArray *parts = [stamp componentsSeparatedByString:@"\n"];
    NSCharacterSet *hex = [NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdef"];
    if (parts.count != 4 || ![parts[0] isEqual:@"TonTon-RA2-private-workspace-v1"] ||
        ![parts[1] isEqual:edition] || [parts[2] length] != 64 || [parts[3] length] ||
        [parts[2] rangeOfCharacterFromSet:hex.invertedSet].location != NSNotFound) return NO;
    NSMutableSet *seen = [NSMutableSet set];
    for (NSDictionary *row in rows) {
        NSString *relative = [row isKindOfClass:NSDictionary.class] ? row[@"path"] : nil;
        if (![relative isKindOfClass:NSString.class] || !relative.length ||
            [seen containsObject:relative]) return NO;
        [seen addObject:relative];
        NSString *file = files;
        for (NSString *part in [relative componentsSeparatedByString:@"/"]) {
            if (!part.length || [part isEqual:@"."] || [part isEqual:@".."]) return NO;
            file = [file stringByAppendingPathComponent:part];
            if (!isKindAt(file, S_IFDIR) && !isKindAt(file, S_IFREG)) return NO;
        }
        if (!isKindAt(file, S_IFREG)) return NO;
        if (![relative isEqual:config] && !matchesFile(file, row)) return NO;
    }
    return [seen containsObject:@"game.exe"] && [seen containsObject:@"gamemd.exe"] &&
           [seen containsObject:config];
}
