# Make copies of Instruments' "Metal System Trace" template that induce a GPU performance state
# (gpuperformancestate 1 = minimum, 2 = medium, 3 = maximum; 0 = none). DTServiceHub holds
# com.apple.private.agx.performance-spi and applies it while recording.
# usage: python3 gpu_state_templates.py <outdir>
# then:  xcrun xctrace record --template <outdir>/mst_ps3.tracetemplate --no-prompt --target-stdout - --launch -- <cmd> ...
import plistlib, sys, os
src = '/Applications/Xcode.app/Contents/Applications/Instruments.app/Contents/Packages/GPU.instrdst/Contents/Templates/Metal System Trace.tracetemplate'
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
for v in (1, 2, 3):
    p = plistlib.load(open(src, 'rb')); objs = p['$objects']
    for o in objs:
        if isinstance(o, dict) and 'NS.keys' in o:
            for j, k in enumerate(o['NS.keys']):
                if objs[k.data] in ('gpuperformancestate', 'gpuperformancestateinternal'):
                    objs.append(v); o['NS.objects'][j] = plistlib.UID(len(objs) - 1)
    plistlib.dump(p, open(os.path.join(out, 'mst_ps%d.tracetemplate' % v), 'wb'), fmt=plistlib.FMT_BINARY)
print('wrote', out)
