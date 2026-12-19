// Find code in a loaded image that references a C string; dump those functions for disassembly.
#import <Metal/Metal.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
struct Seg{ uint64_t lo,hi; std::string name; };
int main(int argc,char**argv){ @autoreleasepool{
  const char* needle=argv[1]; const char* imgsub=argv[2];
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); (void)d; [d newCommandQueue];
  for(uint32_t i=0;i<_dyld_image_count();i++){
    const char* path=_dyld_get_image_name(i); if(!strstr(path,imgsub)) continue;
    auto* mh=(const mach_header_64*)_dyld_get_image_header(i); intptr_t slide=_dyld_get_image_vmaddr_slide(i);
    printf("image %s header %p slide %lx\n",path,mh,slide);
    std::vector<Seg> sects; uint64_t textLo=0,textHi=0;
    auto* lc=(const load_command*)(mh+1);
    for(uint32_t c=0;c<mh->ncmds;c++,lc=(const load_command*)((const char*)lc+lc->cmdsize)){
      if(lc->cmd!=LC_SEGMENT_64) continue; auto* sg=(const segment_command_64*)lc; auto* sc=(const section_64*)(sg+1);
      for(uint32_t k=0;k<sg->nsects;k++){ Seg s{sc[k].addr+slide, sc[k].addr+slide+sc[k].size, std::string(sc[k].segname,strnlen(sc[k].segname,16))+","+std::string(sc[k].sectname,strnlen(sc[k].sectname,16))};
        sects.push_back(s); if(s.name=="__TEXT,__text"){textLo=s.lo;textHi=s.hi;} } }
    // find the string
    std::vector<uint64_t> hits;
    for(auto&s:sects) if(s.name.find("cstring")!=std::string::npos || s.name.find("__const")!=std::string::npos){
      size_t n=strlen(needle)+1;
      for(uint64_t a=s.lo;a+n<=s.hi;a++) if(!memcmp((void*)a,needle,n) && (a==s.lo || ((char*)a)[-1]==0)){ hits.push_back(a); printf("string at %llx in %s\n",a,s.name.c_str()); } }
    // pointers to the string in data
    for(auto&s:sects) if(s.name.rfind("__DATA",0)==0 || s.name.rfind("__AUTH",0)==0) for(uint64_t a=(s.lo+7)&~7ull;a+8<=s.hi;a+=8){ uint64_t v=*(uint64_t*)a; for(auto h:hits) if((v&0xffffffffffffull)==h) printf("pointer to string at %llx in %s\n",a,s.name.c_str()); }
    // ADRP + ADD/LDR references in text
    auto* ins=(const uint32_t*)textLo; size_t N=(textHi-textLo)/4;
    for(size_t k=0;k+1<N;k++){ uint32_t w=ins[k]; if((w&0x9f000000)!=0x90000000) continue; int rd=w&31;
      int64_t imm=((int64_t)(((w>>5)&0x7ffff)<<2 | ((w>>29)&3)))<<12; imm=(imm<<31)>>31; // sign-extend 33 bits
      uint64_t page=((textLo+k*4)&~0xfffull)+imm;
      for(size_t j=k+1;j<k+6 && j<N;j++){ uint32_t v=ins[j]; if((v&0xff800000)==0x91000000 && ((v>>5)&31)==rd){ uint64_t t=page+((v>>10)&0xfff);
          for(auto h:hits) if(t==h){ uint64_t pc=textLo+k*4; Dl_info di{}; dladdr((void*)pc,&di);
            printf("ref at %llx (%s+%llx)\n",pc,di.dli_sname?di.dli_sname:"?",di.dli_saddr?pc-(uint64_t)di.dli_saddr:0); } break; } } }
  }
}}
