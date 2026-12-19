#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <random>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
static void waitUs(double u){ auto s=clk::now(); if(u>2000) usleep((useconds_t)(u-1000)); while(us(s,clk::now())<u){} }
struct Params{int n,c,nbChanged,nbLoads;}; struct Act{int est,lst,p,h;};
static void runBench(FILE* out) {
  NSString* kernelPath = [[NSProcessInfo processInfo].environment objectForKey:@"ER_METAL"];
  std::ifstream f(kernelPath.UTF8String); std::stringstream ss; ss<<f.rdbuf();
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:ss.str().c_str()] options:nil error:&e];
  if(!lib){ fprintf(out,"kernel compile failed: %s\n", e.localizedDescription.UTF8String); return; }
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"energeticReasoning"] error:&e];
  int n=120, nl=52, c=12; std::mt19937 rng(1);
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> bp=[d newBufferWithLength:sizeof(Params) options:o], ba=[d newBufferWithLength:n*sizeof(Act) options:o], bl=[d newBufferWithLength:n*sizeof(Act) options:o],
     bmin=[d newBufferWithLength:n*4 options:o], bmax=[d newBufferWithLength:n*4 options:o], bf=[d newBufferWithLength:4 options:o];
  Act* A=(Act*)ba.contents; Act* L=(Act*)bl.contents;
  for(int i=0;i<n;i++){int est=rng()%400, p=1+rng()%10; A[i]={est, est+(int)(rng()%60), p, (int)(rng()%5)};}
  for(int k=0;k<nl;k++){ L[k]=A[k]; L[k].h=1+rng()%5; A[k].h=L[k].h; }
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLSharedEvent> ev=[d newSharedEvent]; uint64_t val=0;
  for(double gap: {20.0, 3000.0}) {
    std::vector<double> w,g; int nbChanged=1; long un=n-nbChanged, pairs=(long)n*n-un*un; int N = gap>1000? 400 : 1500;
    for(int it=0; it<N; it++){ @autoreleasepool{ waitUs(gap);
      *(Params*)bp.contents={n,c,nbChanged,nl}; *(int*)bf.contents=0;
      auto s=clk::now();
      id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
      [en setComputePipelineState:ps]; id<MTLBuffer> bs[6]={bp,ba,bl,bmin,bmax,bf}; for(int i=0;i<6;i++)[en setBuffer:bs[i] offset:0 atIndex:i];
      [en dispatchThreads:MTLSizeMake(pairs,1,1) threadsPerThreadgroup:MTLSizeMake(ps.threadExecutionWidth,1,1)]; [en endEncoding];
      val++; [cb encodeSignalEvent:ev value:val]; [cb commit];
      while(ev.signaledValue<val){} w.push_back(us(s,clk::now())); [cb waitUntilCompleted]; g.push_back((cb.GPUEndTime-cb.GPUStartTime)*1e6); } }
    std::sort(w.begin(),w.end()); std::sort(g.begin(),g.end());
    fprintf(out, "idle %5.0fus before each launch: GPU exec median %6.1fus | launch->seen median %6.1fus p10 %6.1f p90 %6.1f\n", gap, g[N/2], w[N/2], w[N/10], w[9*N/10]); fflush(out);
  }
}
@interface Delegate : NSObject <NSApplicationDelegate> @property NSWindow* window; @end
@implementation Delegate
- (void)applicationDidFinishLaunching:(NSNotification*)n {
  NSRect r = [[NSScreen mainScreen] frame];
  self.window = [[NSWindow alloc] initWithContentRect:r styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
  self.window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
  self.window.backgroundColor = NSColor.blackColor;
  [self.window makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
  [self.window toggleFullScreen:nil];
  NSString* outPath = [[NSProcessInfo processInfo].environment objectForKey:@"GM_OUT"];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4*NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE,0), ^{
    FILE* out = fopen(outPath.UTF8String, "w");
    fprintf(out, "fullscreen=%d frontmost=%d\n", (int)((self.window.styleMask & NSWindowStyleMaskFullScreen)!=0), (int)NSApp.isActive);
    runBench(out); fclose(out);
    dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; }); });
}
@end
int main(int argc, const char** argv){ @autoreleasepool{ NSApplication* app=[NSApplication sharedApplication]; Delegate* d=[Delegate new]; app.delegate=d; [app setActivationPolicy:NSApplicationActivationPolicyRegular]; [app run]; } }
