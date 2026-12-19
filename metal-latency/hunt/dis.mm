// Dump an ObjC method's machine code with call targets, strings and selectors resolved.
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <mach/mach.h>
#include <mach/mach_vm.h>
static bool rd(uint64_t a, void* out, size_t n){ mach_vm_size_t got=0; return mach_vm_read_overwrite(mach_task_self(), a, n, (mach_vm_address_t)out, &got)==KERN_SUCCESS && got==n; }
int main(int argc,char**argv){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); [d newCommandQueue];
  uint64_t f=0;
  if(!strcmp(argv[1],"-sym")){ void* h=dlsym(RTLD_DEFAULT,argv[2]); if(!h){ printf("no symbol\n"); return 1; } f=(uint64_t)h&0x0000ffffffffffffull; }
  else { Class c=objc_getClass(argv[1]); Method m=class_getInstanceMethod(c,sel_registerName(argv[2])); if(!m){ printf("no method\n"); return 1; } f=(uint64_t)method_getImplementation(m)&0x0000ffffffffffffull; } int n=argc>3?atoi(argv[3]):200;
  FILE* fs=fopen("fn.s","w"); fprintf(fs,".text\n");
  FILE* fa=fopen("fn.ann","w");
  auto* ins=(const uint32_t*)f; uint64_t adrp[32]={0};
  for(int k=0;k<n;k++){ uint32_t w=ins[k]; uint64_t pc=f+k*4; fprintf(fs,".long 0x%08x\n",w);
    char note[512]=""; 
    if((w&0x9f000000)==0x90000000){ int64_t imm=((int64_t)(((w>>5)&0x7ffff)<<2|((w>>29)&3)))<<12; imm=(imm<<31)>>31; adrp[w&31]=(pc&~0xfffull)+imm; }
    else if((w&0xff800000)==0x91000000){ int rn=(w>>5)&31; if(adrp[rn]){ uint64_t t=adrp[rn]+((w>>10)&0xfff); Dl_info di{}; dladdr((void*)t,&di);
        char s[84]={0}; bool printable=rd(t,s,80); for(int i=0;i<4&&printable;i++) if(s[i]&&(s[i]<32||s[i]>126)) printable=false;
        if(printable && s[0]) snprintf(note,sizeof note,"\"%.80s\"",s); else snprintf(note,sizeof note,"&%s",di.dli_sname?di.dli_sname:"?"); } }
    else if((w&0xffc00000)==0xf9400000){ int rn=(w>>5)&31; if(adrp[rn]){ uint64_t t=adrp[rn]+(((w>>10)&0xfff)<<3); uint64_t v=0; if(!rd(t,&v,8)) v=0; Dl_info di{}; 
        const char* sn=nullptr; if(dladdr((void*)(v&0xffffffffffffull),&di)&&di.dli_sname) sn=di.dli_sname;
        char sel[84]={0}; bool ok=v>0x100000000ull && rd(v&0xffffffffffffull,sel,80); if(ok) for(int i=0;i<3;i++) if(sel[i]<32||sel[i]>126) ok=false;
        if(ok) snprintf(note,sizeof note,"load [%llx] = sel/str \"%.80s\"",t,sel); else snprintf(note,sizeof note,"load [%llx] = %llx %s",t,v,sn?sn:""); } }
    else if((w&0xfc000000)==0x94000000){ int64_t off=((int64_t)(w&0x3ffffff)<<38)>>36; uint64_t t=pc+off; Dl_info di{}; dladdr((void*)t,&di);
      snprintf(note,sizeof note,"call %s%s", di.dli_sname?di.dli_sname:"?", (di.dli_saddr&&(uint64_t)di.dli_saddr!=t)?"+off":""); 
      // follow stub: adrp/ldr/br
      uint32_t st[2]={0}; rd(t,st,8); if((st[0]&0x9f000000)==0x90000000 && (st[1]&0xffc00000)==0xf9400000){ int64_t imm=((int64_t)(((st[0]>>5)&0x7ffff)<<2|((st[0]>>29)&3)))<<12; imm=(imm<<31)>>31;
        uint64_t slot=((t&~0xfffull)+imm)+(((st[1]>>10)&0xfff)<<3); uint64_t v=0; rd(slot,&v,8); v&=0xffffffffffffull; Dl_info d2{}; if(dladdr((void*)v,&d2)&&d2.dli_sname) snprintf(note,sizeof note,"call %s (via stub)",d2.dli_sname);} }
    else if((w&0xfc000000)==0x14000000){ int64_t off=((int64_t)(w&0x3ffffff)<<38)>>36; uint64_t t=pc+off; Dl_info di{}; dladdr((void*)t,&di); if(di.dli_saddr && (uint64_t)di.dli_saddr==t) snprintf(note,sizeof note,"tail-call %s",di.dli_sname); }
    if(note[0]) fprintf(fa,"%x %s\n",k*4,note);
    if(w==0xd65f0fff||w==0xd65f03c0){ if(k>8 && getenv("STOPRET")) { n=k+1; break; } }
  }
  fclose(fs); fclose(fa); printf("dumped %d words from %llx\n",n,f);
}}
