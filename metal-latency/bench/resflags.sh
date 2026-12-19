#!/bin/sh
# usage: resflags.sh or_hex clear_hex : the mailbox buffer's kernel resource flags become (flags & ~clear) | or
# (rewritten at IOGPUResourceCreate under lldb: args in x1, flags at +0x14), then the mailbox test runs.
OR=$1; CLR=$2; D=$(cd "$(dirname "$0")" && pwd); C=$(mktemp -t resflags)
cat > "$C" <<CMDS
b beforeMailbox
run
b IOGPUResourceCreate
breakpoint command add 2
p/x *(unsigned int*)(\$x1+0x14)
expr *(unsigned int*)(\$x1+0x14) = (*(unsigned int*)(\$x1+0x14) & ~0x$CLR) | 0x$OR
breakpoint disable 2
continue
DONE
continue
CMDS
lldb -b -s "$C" "$D/resflags" 2>&1 | grep -E "^\(unsigned int\) |^or |^\(unsigned int\) [^$]*= 0x" ; rm -f "$C"
