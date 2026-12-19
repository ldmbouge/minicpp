// GPU energy and performance states over a time window, from IOReport (no root): the "Energy Model"
// channels whose name has "GPU" (energy, with its unit), and the "GPU Stats" GPU performance states.
// usage: gpupower <seconds>
#include <CoreFoundation/CoreFoundation.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
extern "C" {
typedef struct IOReportSubscription* IOReportSubscriptionRef;
CFMutableDictionaryRef IOReportCopyChannelsInGroup(CFStringRef, CFStringRef, uint64_t, uint64_t, uint64_t);
void IOReportMergeChannels(CFMutableDictionaryRef, CFMutableDictionaryRef, CFTypeRef);
IOReportSubscriptionRef IOReportCreateSubscription(void*, CFMutableDictionaryRef, CFMutableDictionaryRef*, uint64_t, CFTypeRef);
CFDictionaryRef IOReportCreateSamples(IOReportSubscriptionRef, CFMutableDictionaryRef, CFTypeRef);
CFDictionaryRef IOReportCreateSamplesDelta(CFDictionaryRef, CFDictionaryRef, CFTypeRef);
CFStringRef IOReportChannelGetGroup(CFDictionaryRef);
CFStringRef IOReportChannelGetSubGroup(CFDictionaryRef);
CFStringRef IOReportChannelGetChannelName(CFDictionaryRef);
CFStringRef IOReportChannelGetUnitLabel(CFDictionaryRef);
int64_t IOReportSimpleGetIntegerValue(CFDictionaryRef, int32_t);
int IOReportStateGetCount(CFDictionaryRef);
CFStringRef IOReportStateGetNameForIndex(CFDictionaryRef, int);
int64_t IOReportStateGetResidency(CFDictionaryRef, int);
}
static void str(CFStringRef s, char* out, size_t n) { out[0] = 0; if (s) CFStringGetCString(s, out, n, kCFStringEncodingUTF8); }
int main(int argc, char** argv)
{
    double const seconds = argc > 1 ? atof(argv[1]) : 1.0;
    CFMutableDictionaryRef energy = IOReportCopyChannelsInGroup(CFSTR("Energy Model"), nullptr, 0, 0, 0);
    CFMutableDictionaryRef stats = IOReportCopyChannelsInGroup(CFSTR("GPU Stats"), nullptr, 0, 0, 0);
    if (!energy or !stats) { printf("no IOReport channels\n"); return 1; }
    IOReportMergeChannels(energy, stats, nullptr);
    CFMutableDictionaryRef subscribed = nullptr;
    IOReportSubscriptionRef sub = IOReportCreateSubscription(nullptr, energy, &subscribed, 0, nullptr);
    CFDictionaryRef a = IOReportCreateSamples(sub, subscribed, nullptr);
    usleep(useconds_t(seconds * 1e6));
    CFDictionaryRef b = IOReportCreateSamples(sub, subscribed, nullptr);
    CFDictionaryRef d = IOReportCreateSamplesDelta(a, b, nullptr);
    CFArrayRef channels = (CFArrayRef)CFDictionaryGetValue(d, CFSTR("IOReportChannels"));
    for (CFIndex i = 0; i < CFArrayGetCount(channels); i++) {
        CFDictionaryRef c = (CFDictionaryRef)CFArrayGetValueAtIndex(channels, i);
        char group[128], subgroup[128], name[128], unit[32];
        str(IOReportChannelGetGroup(c), group, sizeof(group));
        str(IOReportChannelGetSubGroup(c), subgroup, sizeof(subgroup));
        str(IOReportChannelGetChannelName(c), name, sizeof(name));
        if (!strstr(name, "GPU")) continue;
        if (!strcmp(group, "Energy Model")) {
            str(IOReportChannelGetUnitLabel(c), unit, sizeof(unit));
            int64_t const v = IOReportSimpleGetIntegerValue(c, 0);
            double const scale = !strcmp(unit, "nJ") ? 1e-9 : !strcmp(unit, "uJ") ? 1e-6 : !strcmp(unit, "mJ") ? 1e-3 : 1;
            printf("%s: %lld %s (%.3f W)\n", name, (long long)v, unit, v * scale / seconds);
        } else if (!strcmp(subgroup, "GPU Performance States") and !strcmp(name, "GPUPH")) {
            int const n = IOReportStateGetCount(c);
            int64_t total = 0;
            for (int k = 0; k < n; k++) total += IOReportStateGetResidency(c, k);
            printf("%s states:", name);
            for (int k = 0; k < n; k++) {
                int64_t const r = IOReportStateGetResidency(c, k);
                if (total and r * 100 / total >= 1) {
                    char s[32];
                    str(IOReportStateGetNameForIndex(c, k), s, sizeof(s));
                    printf(" %s %lld%%", s, (long long)(r * 100 / total));
                }
            }
            printf("\n");
        }
    }
    return 0;
}
