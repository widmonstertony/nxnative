#pragma once
// Tier 1 scalar 2D border correction. The companion and its reflection are
// bound to the unmodified shader library; other source companions do not compose.
static id<MTLLibrary> border_mask_library(NSString *key, id<MTLLibrary> original,
        NSData *reflection, NSDictionary *json, int specialized,
        NSDictionary **lowered_json, int *variant, NSError **error) {
    *lowered_json = json; *variant = 0;
    if (sampler_limit_count(json[@"bindings"]) <= 16) return original;
    static NSDictionary *manifest; static dispatch_once_t once;
    NSString *directory = [g_msl_dir stringByAppendingPathComponent:@"border-mask-v1"];
    dispatch_once(&once, ^{
        NSData *data = [NSData dataWithContentsOfFile:[directory stringByAppendingPathComponent:@"manifest.json"]];
        manifest = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    });
    NSDictionary *record = manifest[@"shaders"][key];
    // An unsupported/missing mask proof leaves the existing unused-sampler
    // pruning path responsible for the original limit, with its diagnostics.
    if (![record[@"supported"] isEqual:@YES]) return original;
    NSString *reason = nil;
    if (specialized) reason = @"Border mask cannot be combined with another source companion";
    if (!reason && (![manifest[@"schema"] isEqual:@1] || ![manifest[@"chain"] isEqual:@DMSH_CHAIN] ||
        ![manifest[@"kind"] isEqual:@"border-mask-v1"] ||
        ![record[@"proof"] isEqual:@"transparent-zero-r16-mask-v1"])) reason = @"Unproven border-mask manifest";
    NSString *source_name = [key stringByAppendingString:@".metal"], *json_name = [key stringByAppendingString:@".json"];
    if (!reason && (![record[@"source"] isEqual:source_name] || ![record[@"lowered_reflection"] isEqual:json_name] ||
        ![key isEqual:key.lastPathComponent])) reason = @"Invalid border-mask resource path";
    NSData *source = reason ? nil : [NSData dataWithContentsOfFile:[directory stringByAppendingPathComponent:source_name]];
    NSData *lowered_data = reason ? nil : [NSData dataWithContentsOfFile:[directory stringByAppendingPathComponent:json_name]];
    NSData *base = reason ? nil : [NSData dataWithContentsOfFile:
        [g_msl_dir stringByAppendingPathComponent:[key stringByAppendingString:@".metallib"]] options:NSDataReadingMappedIfSafe error:nil];
    if (!reason && (![record[@"source_sha256"] isEqual:nonpoint_digest(source)] ||
        ![record[@"lowered_reflection_sha256"] isEqual:nonpoint_digest(lowered_data)] ||
        ![record[@"reflection_sha256"] isEqual:nonpoint_digest(reflection)] ||
        ![record[@"base_library_sha256"] isEqual:nonpoint_digest(base)])) reason = @"Border-mask source/library/reflection hash mismatch";
    NSDictionary *lowered = reason ? nil : [NSJSONSerialization JSONObjectWithData:lowered_data options:0 error:nil];
    NSMutableDictionary *expected = [json mutableCopy];
    NSMutableArray *bindings = [NSMutableArray array]; NSMutableDictionary *by_name = [NSMutableDictionary dictionary];
    for (NSDictionary *binding in json[@"bindings"]) {
        NSMutableDictionary *copy = [binding mutableCopy]; [bindings addObject:copy];
        if (!binding[@"msl_name"] || by_name[binding[@"msl_name"]]) { reason = @"Duplicate border-mask reflection name"; break; }
        by_name[binding[@"msl_name"]] = copy;
    }
    NSArray *converted = record[@"converted"]; NSMutableSet *used = [NSMutableSet set];
    if (!reason && (![converted isKindOfClass:NSArray.class] || !converted.count)) reason = @"Empty border-mask conversion proof";
    for (NSDictionary *conversion in reason ? @[] : converted) {
        NSString *mask_name = conversion[@"mask_name"], *texture_name = conversion[@"texture_name"], *sampler_name = conversion[@"sampler_name"];
        if (![mask_name isKindOfClass:NSString.class] || ![texture_name isKindOfClass:NSString.class] || ![sampler_name isKindOfClass:NSString.class]) { reason = @"Invalid border-mask proof identifier"; break; }
        NSMutableDictionary *mask = by_name[mask_name], *sampler = by_name[sampler_name]; NSDictionary *texture = by_name[texture_name];
        if (!mask || !sampler || !texture || [used containsObject:mask_name] ||
            ![mask_name isEqual:[sampler_name stringByAppendingString:@"_w"]] ||
            ![mask[@"msl_type"] isEqual:@"sampler"] || ![sampler[@"msl_type"] isEqual:@"sampler"] ||
            ![mask[@"border_bit"] isEqual:conversion[@"border_bit"]] || ![mask[@"arg_id"] isEqual:conversion[@"arg_id"]] ||
            ![texture[@"msl_type"] isEqual:@"texture2d<float>"] ||
            !([texture[@"kind"] isEqual:@"tex"] || [texture[@"kind"] isEqual:@"tex_ubo"]) ||
            ![mask[@"kind"] isEqual:sampler[@"kind"]] || ![mask[@"reg"] isEqual:sampler[@"reg"]]) {
            reason = @"Border-mask conversion does not match original binding"; break;
        }
        [used addObject:mask_name]; NSNumber *aid = mask[@"arg_id"], *bit = mask[@"border_bit"];
        [mask setDictionary:texture]; mask[@"msl_name"] = mask_name; mask[@"arg_id"] = aid; mask[@"border_mask"] = @YES;
        sampler[@"border_mask_sampler"] = @YES; sampler[@"border_bit"] = bit;
    }
    expected[@"bindings"] = bindings;
    NSInteger count = sampler_limit_count(bindings);
    if (!reason && (![expected isEqual:lowered] || ![record[@"original_sampler_count"] isEqual:@(sampler_limit_count(json[@"bindings"]))] ||
        count < 0 || count > 16 || ![record[@"remaining_sampler_count"] isEqual:@(count)])) reason = @"Border-mask lowered reflection mismatch";
    if (reason) { if (error) *error = [NSError errorWithDomain:@"NVNBorderMask" code:1 userInfo:@{NSLocalizedDescriptionKey:reason}]; return nil; }
    NSString *text = [[NSString alloc] initWithData:source encoding:NSUTF8StringEncoding];
    if (!text) { if (error) *error = [NSError errorWithDomain:@"NVNBorderMask" code:2 userInfo:@{NSLocalizedDescriptionKey:@"Border-mask source is not UTF-8"}]; return nil; }
    MTLCompileOptions *options = [MTLCompileOptions new]; options.languageVersion = MTLLanguageVersion3_0;
    options.preserveInvariance = YES; options.fastMathEnabled = NO;
    id<MTLLibrary> library = [g_dev newLibraryWithSource:text options:options error:error];
    if (library) { *lowered_json = lowered; *variant = 1; MLOG("Border-mask shader %s: %ld samplers remain", key.UTF8String, (long)count); }
    return library;
}
