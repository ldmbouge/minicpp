// Dump every ObjC class (methods, properties, ivars) of the loaded Metal / IOGPU / AGX images.
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <mach-o/dyld.h>
#include <cstdio>
#include <cstring>
int main(int argc,char**argv){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); [d newCommandQueue]; [d newSharedEvent];
  if(@available(macOS 26.0,*)){ (void)[d newMTL4CommandQueue]; }
  FILE* f=fopen(argv[1],"w");
  for(uint32_t i=0;i<_dyld_image_count();i++){ const char* path=_dyld_get_image_name(i);
    if(!(strstr(path,"/Metal.framework/")||strstr(path,"IOGPU")||strstr(path,"AGXMetal")||strstr(path,"MetalTools")||strstr(path,"MTLCompiler")||strstr(path,"GPUCompiler"))) continue;
    unsigned nc=0; const char** names=objc_copyClassNamesForImage(path,&nc); fprintf(f,"#IMAGE %s (%u classes)\n",path,nc);
    for(unsigned c=0;c<nc;c++){ Class cl=objc_getClass(names[c]); if(!cl) continue; Class sup=class_getSuperclass(cl);
      fprintf(f,"CLASS %s : %s\n",names[c],sup?class_getName(sup):"-");
      for(int meta=0;meta<2;meta++){ unsigned n=0; Method* ms=class_copyMethodList(meta?object_getClass(cl):cl,&n);
        for(unsigned k=0;k<n;k++) fprintf(f,"  %c%s  %s\n",meta?'+':'-',sel_getName(method_getName(ms[k])),method_getTypeEncoding(ms[k])?:""); free(ms); }
      unsigned np=0; objc_property_t* pr=class_copyPropertyList(cl,&np); for(unsigned k=0;k<np;k++) fprintf(f,"  @%s  %s\n",property_getName(pr[k]),property_getAttributes(pr[k])); free(pr);
      unsigned ni=0; Ivar* iv=class_copyIvarList(cl,&ni); for(unsigned k=0;k<ni;k++) fprintf(f,"  $%s  %s\n",ivar_getName(iv[k]),ivar_getTypeEncoding(iv[k])?:""); free(iv); }
    free(names); }
  fclose(f);
}}
