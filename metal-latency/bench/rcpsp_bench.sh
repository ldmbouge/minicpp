#!/bin/zsh
# RCPSP solve times of CumulativeMetal: ER on the CPU, ER-GPU as on the branch (one command buffer
# per launch) with the default threshold and with threshold 0, and ER-GPU with the GPU loop
# (MINICPP_METAL_LOOP=1) with both thresholds. Runs one at a time (the GPU is shared).
# usage: rcpsp_bench.sh <reps> <timeout s> <instance.json>...   (from the clone's root, after building
#        rcpsp_cli in build/); prints CSV: instance,config,rep,solve s,nodes,makespan
#        CONFIGS="loop loop-thr0" runs only those configurations
reps=$1; timeout=$2; shift 2
configs=(
  "cpu|-a ER|"
  "branch|-a ER-GPU|"
  "branch-thr0|-a ER-GPU|MINICPP_METAL_THRESHOLD=0"
  "loop|-a ER-GPU|MINICPP_METAL_LOOP=1"
  "loop-thr0|-a ER-GPU|MINICPP_METAL_LOOP=1 MINICPP_METAL_THRESHOLD=0"
)
echo "instance,config,rep,solve,nodes,makespan"
for instance in "$@"; do
  for rep in $(seq 1 $reps); do
    for c in $configs; do
      name=${c%%|*}; rest=${c#*|}; args=${rest%%|*}; vars=${rest#*|}
      [[ -n $CONFIGS && " $CONFIGS " != *" $name "* ]] && continue
      out=$(env ${=vars} ./build/examples/rcpsp_cli -t $timeout ${=args} -i $instance 2>&1)
      solve=$(print -r -- "$out" | awk '/^Solve Time/ {print $4}')
      nodes=$(print -r -- "$out" | awk '/^Nodes/ {print $3}')
      makespan=$(print -r -- "$out" | awk '/^Makespan/ {m=$3} END {print m}')
      print -r -- "$(basename $instance .json),$name,$rep,$solve,$nodes,$makespan"
    done
  done
done
