// A capture of everything the process sends to the GPU, for Xcode or gpudebug (cs_bench -capture). It has to start
// before the first command queue is made.
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>

void capture_start(const char *path) {
  setenv("MTL_CAPTURE_ENABLED", "1", 1); // read when Metal makes its first device
  MTLCaptureDescriptor *what = [MTLCaptureDescriptor new];
  what.captureObject = MTLCreateSystemDefaultDevice();
  what.destination = MTLCaptureDestinationGPUTraceDocument;
  what.outputURL = [NSURL fileURLWithPath:@(path)];
  NSError *error = nil;
  if (![MTLCaptureManager.sharedCaptureManager startCaptureWithDescriptor:what error:&error]) {
    fprintf(stderr, "[RED] no capture to %s: %s\n", path, error.localizedDescription.UTF8String);
    exit(2);
  }
}

void capture_stop(void) { [MTLCaptureManager.sharedCaptureManager stopCapture]; }
