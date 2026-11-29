#pragma once
// Read-only replay preserves the vertex layer as a flat primitive varying.
// Independent ordinary entries remain in the original library. Only a layered
// draw selects these companions, paired with an explicitly covered fragment.
static BOOL primitive_layer_library(NSString *key, NSData *reflection, NSDictionary *json,
        id<MTLLibrary> *output, NSDictionary **proof, NSError **error) {
    *output = nil; *proof = nil;
    static NSDictionary *manifest; static dispatch_once_t once;
    NSString *directory = [g_msl_dir stringByAppendingPathComponent:@"primitive-layer-v1"];
    dispatch_once(&once, ^{
        NSData *data = [NSData dataWithContentsOfFile:[directory stringByAppendingPathComponent:@"manifest.json"]];
        manifest = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    });
    NSDictionary *record = manifest[@"shaders"][key];
    if (!record || ![record[@"supported"] isEqual:@YES]) return YES;
    NSString *reason = nil;
    if (![manifest[@"schema"] isEqual:@1] || ![manifest[@"chain"] isEqual:@DMSH_CHAIN] ||
        ![manifest[@"kind"] isEqual:@"primitive-layer-v1"] ||
        ![record[@"proof"] isEqual:@"primitive-flat-readonly-v1"] || ![record[@"slot"] isEqual:@30])
        reason = @"Unproven primitive-layer manifest";
    NSString *name = [key stringByAppendingString:@".metal"];
    if (!reason && (![key isEqual:key.lastPathComponent] || ![record[@"source"] isEqual:name] ||
        ![record[@"stage"] isEqual:json[@"stage"]])) reason = @"Primitive-layer key/stage/path mismatch";
    NSMutableDictionary *entries = [NSMutableDictionary new];
    for (NSString *field in @[@"entry", @"entry_z", @"entry_layer", @"entry_layer_z", @"entry_u"])
        if (json[field]) entries[field] = json[field];
    if (!reason && ![record[@"entries"] isEqual:entries]) reason = @"Primitive-layer entries changed";
    if (!reason && [json[@"stage"] isEqual:@"vs"] &&
        (![record[@"paired_pixels"] isKindOfClass:NSArray.class] || ![record[@"paired_pixels"] count] ||
         !json[@"entry_layer"] || json[@"entry_tf"])) reason = @"Missing independent vertex/pixel pair proof";
    for (NSDictionary *binding in json[@"bindings"]) {
        NSString *kind = binding[@"kind"], *type = binding[@"msl_type"];
        BOOL valid = NO;
        if ([kind isEqual:@"c1"] || [kind isEqual:@"cbuf"] || [kind isEqual:@"border"] ||
            [kind isEqual:@"drvcb"] || [kind isEqual:@"support"]) valid = [type hasPrefix:@"constant "];
        else if ([kind isEqual:@"sbuf"]) valid = [binding[@"rw"] isEqual:@NO] && [type hasPrefix:@"const device "];
        else if ([kind isEqual:@"tex"] || [kind isEqual:@"tbuf"] || [kind isEqual:@"texu"])
            valid = [type hasPrefix:@"texture"] && (![type containsString:@"access::"] ||
                    [type containsString:@"access::sample>"] || [type containsString:@"access::read>"]);
        else if ([@[@"samp", @"sampt", @"sampu", @"samp_tex", @"samp_ubo"] containsObject:kind]) valid = [type isEqual:@"sampler"];
        if (!valid || [binding[@"rw"] boolValue] || [binding[@"atomic"] boolValue]) reason = @"Primitive replay resource is not explicitly read-only";
    }
    NSData *source = reason ? nil : [NSData dataWithContentsOfFile:[directory stringByAppendingPathComponent:name]];
    NSData *base = reason ? nil : [NSData dataWithContentsOfFile:
        [g_msl_dir stringByAppendingPathComponent:[key stringByAppendingString:@".metallib"]] options:NSDataReadingMappedIfSafe error:nil];
    if (!reason && (![record[@"source_sha256"] isEqual:nonpoint_digest(source)] ||
        ![record[@"reflection_sha256"] isEqual:nonpoint_digest(reflection)] ||
        ![record[@"library_sha256"] isEqual:nonpoint_digest(base)])) reason = @"Primitive source/library/reflection hash mismatch";
    NSString *text = source ? [[NSString alloc] initWithData:source encoding:NSUTF8StringEncoding] : nil;
    if (!reason && !text) reason = @"Primitive-layer source is not UTF-8";
    if (reason) {
        if (error) *error = [NSError errorWithDomain:@"NVNPrimitiveLayer" code:1 userInfo:@{NSLocalizedDescriptionKey:reason}];
        return NO;
    }
    MTLCompileOptions *options = [MTLCompileOptions new]; options.languageVersion = MTLLanguageVersion3_0;
    options.preserveInvariance = YES; options.fastMathEnabled = NO;
    *output = [g_dev newLibraryWithSource:text options:options error:error];
    if (!*output) return NO;
    *proof = record; return YES;
}

static id<MTLFunction> primitive_layer_function(id<MTLLibrary> library, NSString *name,
        NSUInteger argument_index, NSUInteger expected_length, NSError **error) {
    id<MTLFunction> function = name ? [library newFunctionWithName:name] : nil;
    if (function.functionConstantsDictionary.count)
        function = [library newFunctionWithName:name constantValues:[MTLFunctionConstantValues new] error:error];
    if (!function || [function newArgumentEncoderWithBufferIndex:argument_index].encodedLength != expected_length) {
        if (error) *error = [NSError errorWithDomain:@"NVNPrimitiveLayer" code:2 userInfo:@{NSLocalizedDescriptionKey:@"Primitive entry missing or argument layout changed"}];
        return nil;
    }
    return function;
}
