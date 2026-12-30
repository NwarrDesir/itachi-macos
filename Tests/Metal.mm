#import <Metal/Metal.h>
#include <cstdio>

int main() {
    @autoreleasepool {
        auto gpu = MTLCreateSystemDefaultDevice();
        if (!gpu) {
            fprintf(stderr, "Metal indisponible\n");
            return 1;
        }
        NSError* error = nil;
        auto options = [MTLCompileOptions new];
        options.mathMode = MTLMathModeSafe;
        options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
        for (NSString* shader in @[ @"Raster.metal", @"Display.metal" ]) {
            auto files = [shader isEqual:@"Raster.metal"] ? @[ @"GSLayout.h", shader ] : @[ shader ];
            auto source = [NSMutableString string];
            for (NSString* file in files) {
                auto path = [@"Sources/Metal" stringByAppendingPathComponent:file];
                auto text = [NSString stringWithContentsOfFile:path
                                                      encoding:NSUTF8StringEncoding
                                                         error:&error];
                if (!text) {
                    fprintf(stderr, "%s\n", error.localizedDescription.UTF8String);
                    return 1;
                }
                [source appendFormat:@"%@\n", text];
            }
            auto lib = [gpu newLibraryWithSource:source options:options error:&error];
            if (!lib) {
                fprintf(stderr, "%s\n", error.localizedDescription.UTF8String);
                return 1;
            }
            printf("%s  %s\n", shader.UTF8String,
                   [lib.functionNames componentsJoinedByString:@", "].UTF8String);
        }
    }
}
