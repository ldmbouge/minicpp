import subprocess
subprocess.run(['clang','-c','-arch','arm64','fn.s','-o','fn.o'],check=True)
out=subprocess.run(['objdump','-d','--no-show-raw-insn','fn.o'],capture_output=True,text=True).stdout.splitlines()
ann={}
for l in open('fn.ann'):
    o,t=l.split(' ',1); ann[int(o,16)]=t.strip()
for l in out:
    l=l.rstrip()
    try: off=int(l.split(':')[0].strip(),16)
    except: continue
    print('%-52s %s'%(l.replace('\t',' '), ('; '+ann[off]) if off in ann else ''))
