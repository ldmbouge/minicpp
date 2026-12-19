#include <CoreFoundation/CoreFoundation.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <map>
typedef struct IOReportSubscription* IOReportSubscriptionRef;
extern "C" {
CFMutableDictionaryRef IOReportCopyChannelsInGroup(CFStringRef, CFStringRef, uint64_t, uint64_t, uint64_t);
IOReportSubscriptionRef IOReportCreateSubscription(void*, CFMutableDictionaryRef, CFMutableDictionaryRef*, uint64_t, CFTypeRef);
CFDictionaryRef IOReportCreateSamples(IOReportSubscriptionRef, CFMutableDictionaryRef, CFTypeRef);
CFDictionaryRef IOReportCreateSamplesDelta(CFDictionaryRef, CFDictionaryRef, CFTypeRef);
CFStringRef IOReportChannelGetGroup(CFDictionaryRef);
CFStringRef IOReportChannelGetSubGroup(CFDictionaryRef);
CFStringRef IOReportChannelGetChannelName(CFDictionaryRef);
int IOReportStateGetCount(CFDictionaryRef);
CFStringRef IOReportStateGetNameForIndex(CFDictionaryRef, int);
int64_t IOReportStateGetResidency(CFDictionaryRef, int);
}
static std::string str(CFStringRef s){ if(!s) return ""; char b[256]; CFStringGetCString(s,b,sizeof b,kCFStringEncodingUTF8); return b; }
int main(int argc, char** argv){
  std::string cmd; for(int i=1;i<argc;i++){ cmd += argv[i]; cmd += " "; }
  CFMutableDictionaryRef ch = IOReportCopyChannelsInGroup(CFSTR("GPU Stats"), nullptr, 0,0,0);
  if(!ch){ printf("no GPU Stats channels\n"); return 1; }
  CFMutableDictionaryRef subbed=nullptr; IOReportSubscriptionRef sub = IOReportCreateSubscription(nullptr, ch, &subbed, 0, nullptr);
  CFDictionaryRef a = IOReportCreateSamples(sub, subbed, nullptr);
  int rc = system(cmd.c_str()); (void)rc;
  CFDictionaryRef b = IOReportCreateSamples(sub, subbed, nullptr);
  CFDictionaryRef d = IOReportCreateSamplesDelta(a, b, nullptr);
  CFArrayRef arr = (CFArrayRef)CFDictionaryGetValue(d, CFSTR("IOReportChannels"));
  for(CFIndex i=0;i<CFArrayGetCount(arr);i++){
    CFDictionaryRef c=(CFDictionaryRef)CFArrayGetValueAtIndex(arr,i);
    std::string sg=str(IOReportChannelGetSubGroup(c)), nm=str(IOReportChannelGetChannelName(c));
    if(sg!="GPU Performance States") continue;
    int n=IOReportStateGetCount(c); int64_t tot=0; std::vector<std::pair<std::string,int64_t>> v;
    for(int k=0;k<n;k++){ int64_t r=IOReportStateGetResidency(c,k); tot+=r; v.push_back({str(IOReportStateGetNameForIndex(c,k)),r}); }
    if(tot==0) continue;
    fprintf(stderr,"[%s/%s]", sg.c_str(), nm.c_str());
    for(auto& [s,r]: v) if(r*1000/tot>=5) fprintf(stderr," %s=%.1f%%", s.c_str(), 100.0*r/tot);
    fprintf(stderr,"\n");
  }
}
