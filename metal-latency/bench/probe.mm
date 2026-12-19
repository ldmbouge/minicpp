#import <Metal/Metal.h>
#include <cstdio>
int main(int argc,char**argv){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice();
  const char* tests[][2]={
   {"fence system", "kernel void k(device atomic_uint* m){ atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_system); }"},
   {"fence device", "kernel void k(device atomic_uint* m){ atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device); }"},
   {"coherent device", "kernel void k(coherent(device) device atomic_uint* m){ atomic_store_explicit(m,1,memory_order_relaxed); }"},
   {"store release", "kernel void k(device atomic_uint* m){ atomic_store_explicit(m,1,memory_order_release); }"},
   {"load acquire", "kernel void k(device atomic_uint* m){ uint x = atomic_load_explicit(m,memory_order_acquire); atomic_store_explicit(m+1,x,memory_order_relaxed);}"},
   {"seq_cst store", "kernel void k(device atomic_uint* m){ atomic_store_explicit(m,1,memory_order_seq_cst); }"},
  };
  for(auto& t: tests){
    MTLCompileOptions* o=[MTLCompileOptions new]; o.languageVersion=MTLLanguageVersion3_2;
    NSString* s=[NSString stringWithFormat:@"#include <metal_stdlib>\nusing namespace metal;\n%s", t[1]];
    NSError* e=nil; id<MTLLibrary> l=[d newLibraryWithSource:s options:o error:&e];
    printf("%-16s %s\n", t[0], l? "OK" : [[e.localizedDescription componentsSeparatedByString:@"\n"][0] UTF8String]);
  }
}}
