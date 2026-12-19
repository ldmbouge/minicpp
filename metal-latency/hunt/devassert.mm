#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <cstdio>
#include <initializer_list>
#include <mach/mach.h>
int main(){ @autoreleasepool{
  id d=MTLCreateSystemDefaultDevice();
  Ivar iv=class_getInstanceVariable(objc_getClass("IOGPUMetalDevice"),"_deviceRef"); if(!iv){ printf("no ivar\n"); return 1; }
  void* ref=*(void**)((char*)(__bridge void*)d+ivar_getOffset(iv));
  auto fn=(int(*)(void*,uint64_t,uint64_t,uint32_t*))dlsym(RTLD_DEFAULT,"IOGPUDeviceCreateDeviceAssertion");
  for(uint64_t t: {0ull,1ull,2ull,3ull,4ull,5ull,6ull,7ull,8ull,16ull,32ull,64ull,128ull,256ull}) for(uint64_t o: {0ull,1ull}){
    uint32_t port=0; int r=fn(ref,t,o,&port); printf("type %3llu opt %llu -> 0x%08x port %u\n",t,o,r,port); if(!r && port) mach_port_deallocate(mach_task_self(),port); }
}}
