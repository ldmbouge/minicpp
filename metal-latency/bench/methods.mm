#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
int main(){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue];
  const char* keys[]={"perf","Perf","power","Power","clock","Clock","latency","Latency","priority","Priority","wake","Wake","idle","Idle","boost","Boost","pstate","PState","throttl","Throttl","realtime","Realtime","RealTime","qos","QoS","Qos"};
  for(id obj: @[d, q]){
    printf("== %s and superclasses\n", class_getName([obj class])); std::set<std::string> seen;
    for(Class c=[obj class]; c; c=class_getSuperclass(c)){ unsigned n=0; Method* m=class_copyMethodList(c,&n);
      for(unsigned i=0;i<n;i++){ const char* s=sel_getName(method_getName(m[i])); for(auto k: keys) if(strstr(s,k)){ if(seen.insert(s).second) printf("  %-28s %s\n", class_getName(c), s); break; } } free(m); }
  }
}}
