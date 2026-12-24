"""Prespecified physical CUDA microbatch pilot; no timing substitution."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import subprocess

POLICIES=('fresh','serial','pinned1','pinned2')
CASES=(('vadd',262144),('vadd',1048576),('reduce',1048576),('matmul',256))
SMOKE=(('vadd',257),('reduce',65537),('matmul',33))
SEEDS=(8101,8102,8103,8104,8105)
WARM,JOBS=2,8
PARAM='IDR_CUDA_MEMORY_BUDGET_BYTES'


def require(ok,msg):
    if not ok:
        raise ValueError(msg)


def append(path,row):
    with path.open('a') as f:
        f.write(json.dumps(row,sort_keys=True)+'\n')


def run(argv,env):
    return subprocess.run(list(map(str,argv)),env=env,capture_output=True,text=True,timeout=120)


def rows(p):
    require(p.returncode==0,f'command failed {p.returncode}: {p.stderr[:500]}')
    return [json.loads(x) for x in p.stdout.splitlines()]


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    args=ap.parse_args()
    build=args.build.resolve(); out=args.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    require(not any(out.iterdir()),'refuse to overwrite an evidence directory')
    clean={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
    cuda,cpu,pipe=(build/k for k in ('idr-workload-cuda','idr-workload','idr-workload-pipeline'))
    probe=rows(run([cuda,'--probe','cuda',0],clean))[0]
    require(probe['mode']=='native' and probe['backend']=='cuda','no native CUDA')
    (out/'gpu-probe.json').write_text(json.dumps(probe,indent=2)+'\n')

    def reference(stage,kind,size,seed,warm,count):
        for i in range(count):
            s=seed+warm+i
            ref=rows(run([cpu,'cpu',kind,size,s,0,1],clean))[0]
            require(ref['verified'] and ref['backend']=='cpu' and ref['mode']=='native','CPU reference')
            append(out/'references.jsonl',dict(stage=stage,kind=kind,size=size,seed=seed,index=i,job_seed=s,digest=ref['digest']))

    def case(stage,policy,kind,size,seed,warm,count,env=clean):
        p=run([pipe,policy,kind,size,seed,warm,count],env)
        rr=rows(p); require(len(rr)==count+1 and rr[0]['record']=='batch','record count')
        append(out/'batches.jsonl',dict(stage=stage,batch=rr[0],records=rr[1:]))
        print('PASS',stage,policy,kind,size,seed,flush=True)

    for k,n in SMOKE:
        reference('smoke',k,n,8001,1,3)
        for policy in POLICIES:
            case('smoke',policy,k,n,8001,1,3)
    # Two slots require 2 * 12 * 257 bytes, not just one slot's payload.
    boundary=2*12*257
    for budget in (boundary-1,boundary):
        env=dict(clean,**{PARAM:str(budget)})
        p=run([pipe,'pinned2','vadd',257,8051,0,3],env)
        result=dict(budget=budget,exit=p.returncode,stderr=p.stderr.strip(),
                    rows=[json.loads(x) for x in p.stdout.splitlines()])
        append(out/'boundary.jsonl',result)
        require((p.returncode==3 and not result['rows'] and 'GPU memory admission rejected' in p.stderr)
                if budget<boundary else p.returncode==0,'two-slot boundary')
    reference('boundary','vadd',257,8051,0,3)
    invalid=(['unknown','vadd',1,1,0,1],['pinned2','vadd',0,1,0,1],
             ['pinned2','matmul',513,1,0,1],['pinned2','vadd',1,1,9,1],
             ['pinned2','reduce',1,1,0,17],['pinned2','reduce',1,4294967295,0,1])
    for a in invalid:
        p=run([pipe,*a],clean)
        require(p.returncode==2 and not p.stdout,'invalid input accepted')
        append(out/'invalid.jsonl',dict(args=a,exit=p.returncode,stdout=p.stdout))
    # Independent paired replicas: all modes see the same seeds and shape.
    # Deterministic interleaving controls order effects, not GPU thermal drift.
    for k,n in CASES:
        for replica in SEEDS:
            base=replica*100
            reference('benchmark',k,n,base,WARM,JOBS)
            order=list(POLICIES); random.Random(replica*100000+n).shuffle(order)
            for mode in order:
                case('benchmark',mode,k,n,base,WARM,JOBS)
    (out/'status.json').write_text(json.dumps(dict(state='passed',mode='physical_native',
        benchmark_batches=len(CASES)*len(SEEDS)*len(POLICIES),
        smoke_batches=len(SMOKE)*len(POLICIES),boundary_cases=2,invalid_cases=len(invalid),
        binary_sha256={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in (cuda,cpu,pipe)}),indent=2)+'\n')


if __name__=='__main__':
    main()
