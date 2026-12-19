#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <cstdio>
#include <cstring>
int main(int argc,char**argv){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id q=[d newCommandQueue];
  for(Class c=[q class]; c; c=class_getSuperclass(c)){ printf("class %s\n", class_getName(c));
    unsigned n=0; Method* ms=class_copyMethodList(c,&n);
    for(unsigned i=0;i<n;i++){ const char* s=sel_getName(method_getName(ms[i])); if(strcasestr(s,"prior")||strcasestr(s,"perf")||strcasestr(s,"realtime")||strcasestr(s,"latency")||strcasestr(s,"backgr")||strcasestr(s,"qos")) printf("   -%s  %s\n",s,method_getTypeEncoding(ms[i])); }
    unsigned ni=0; Ivar* iv=class_copyIvarList(c,&ni); for(unsigned i=0;i<ni;i++){ const char* s=ivar_getName(iv[i]); if(strcasestr(s,"prior")) printf("   ivar %s\n",s);} }
  MTLCommandQueueDescriptor* qd=[MTLCommandQueueDescriptor new]; for(Class c=[qd class]; c; c=class_getSuperclass(c)){ unsigned n=0; Method* ms=class_copyMethodList(c,&n);
    for(unsigned i=0;i<n;i++){ const char* s=sel_getName(method_getName(ms[i])); printf("desc %s -%s\n",class_getName(c),s);} }
}}
