"""Run versioned native workload pilot; never synthesize GPU timing."""
import argparse
import hashlib
import itertools
import json
import os
from pathlib import Path
import platform
import shlex
import statistics
import subprocess
import time

ROOT=Path(__file__).resolve().parents[2]
SIZES={'vadd':(1024,65536,1048576),'reduce':(1024,65536,1048576),'matmul':(32,128,256)}
SMOKE={'vadd':(1,257,65537),'reduce':(1,257,65537),'matmul':(1,17,33)}
SEEDS=(3001,3002,3003)
METRICS=('setup_ns','h2d_ns','compute_ns','d2h_ns','total_ns')
SOURCES=('research/workloads/workload.h','research/workloads/workload_cpu.c',
         'research/workloads/workload_main.c','research/workloads/workload_cuda_stub.c',
         'research/workloads/workload_cuda.cu','research/workloads/benchmark.py',
         'research/workloads/protocol.md','tests/workload_test.c','Makefile')


def checked(cond,msg):
    if not cond:
        raise ValueError(msg)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def launch(binary,backend,workload,size,seed,warmups,repeats,device):
    command=[str(binary),backend,workload,str(size),str(seed),str(warmups),str(repeats)]
    if backend=='cuda':
        command.append(str(device))
    result=subprocess.run(command,check=True,capture_output=True,text=True,timeout=120)
    rows=[json.loads(line) for line in result.stdout.splitlines()]
    checked(len(rows)==repeats,f'expected {repeats} complete rows, got {len(rows)}')
    return rows


def validate(rows,backend,workload,size,seed,repeats,device):
    required={'contract','mode','backend','workload','size','seed','repeat','device',
              'input_bytes','output_bytes','verified','digest',*METRICS}
    elements=size*size if workload=='matmul' else size
    inputs=elements*4*(1 if workload=='reduce' else 2)
    outputs=8 if workload=='reduce' else elements*4
    for i,r in enumerate(rows):
        checked(set(r) in (required,required|{'device_payload_bytes'}) and (r['contract'],r['mode'],r['backend'],r['workload'],r['size'],
                 r['seed'],r['repeat'],r['device'])==(1,'native',backend,workload,size,seed,i,
                                                     device if backend=='cuda' else -1),'identity')
        if 'device_payload_bytes' in r:
            payload=inputs+outputs+(8*min(1024,(size+255)//256) if workload=='reduce' else 0)
            checked(type(r['device_payload_bytes']) is int and r['device_payload_bytes']==(payload if backend=='cuda' else 0),'device payload accounting')
        checked(r['verified'] is True and r['input_bytes']==inputs and r['output_bytes']==outputs,'output metadata')
        checked(isinstance(r['digest'],str) and len(r['digest'])==16 and
                all(c in '0123456789abcdef' for c in r['digest']),'digest')
        checked(all(type(r[m]) is int and r[m]>=0 for m in METRICS) and r['total_ns']>0,'timing bounds')
        checked(r['h2d_ns']+r['d2h_ns']<=r['total_ns'],'host transfer exceeds total')
        if backend=='cpu':
            checked(r['setup_ns']==r['h2d_ns']==r['d2h_ns']==0 and
                    r['total_ns']==r['compute_ns'],'CPU timing semantics')
    checked(len(rows)==repeats and len({r['digest'] for r in rows})==1 and
            len({r['setup_ns'] for r in rows})==1,'missing row or inconsistent result')
    return rows[0]['digest']


def probe(binary,backend,device):
    args=[str(binary),'--probe',backend]
    if backend=='cuda':
        args.append(str(device))
    result=subprocess.run(args,capture_output=True,text=True,timeout=30)
    if result.returncode:
        raise RuntimeError(f'{backend} probe failed; no timings will be written: {result.stderr.strip()}')
    info=json.loads(result.stdout)
    checked(info['backend']==backend and info['mode']=='native','probe metadata')
    if backend=='cuda':
        checked(info['device']==device and info['memory_bytes']>0 and
                info['driver_version']>0 and info['runtime_version']>0,'CUDA metadata')
    return info


def check_case(binary,backend,workload,size,seed,warmups,repeats,device,cpu_reference):
    rows=launch(binary,backend,workload,size,seed,warmups,repeats,device)
    digest=validate(rows,backend,workload,size,seed,repeats,device)
    if cpu_reference:
        ref=launch(cpu_reference,'cpu',workload,size,seed,0,1,0)
        checked(digest==validate(ref,'cpu',workload,size,seed,1,0),'CPU/CUDA digest mismatch')
    return rows


def smoke(binary,backend,device,cpu_reference):
    for workload,sizes in SMOKE.items():
        for size in sizes:
            a=check_case(binary,backend,workload,size,3001,1,2,device,cpu_reference)
            b=check_case(binary,backend,workload,size,3001,0,1,device,cpu_reference)
            checked(a[0]['digest']==b[0]['digest'],'deterministic replay')
    for args in (('cpu','vadd','0','1','0','1'),('cpu','vadd','4194305','1','0','1'),
                 ('cpu','matmul','513','1','0','1'),('cpu','reduce','1','0','0','1'),
                 ('cpu','reduce','1','1','101','1'),('cpu','reduce','1','1','0','0'),
                 ('cpu','unknown','1','1','0','1'),('cpu','reduce','1x','1','0','1'),
                 ('cpu','reduce','1','1','0','1','2')):
        result=subprocess.run([str(binary),*args],capture_output=True,text=True,timeout=10)
        checked(result.returncode==2 and not result.stdout,f'invalid CLI accepted {args}')
    if backend=='cpu':
        # The default CPU-only executable cannot serve CUDA requests.
        result=subprocess.run([str(binary),'cuda','vadd','1','1','0','1'],
                              capture_output=True,text=True,timeout=10)
        checked(result.returncode==3 and not result.stdout and 'not built' in result.stderr,
                'CUDA unavailable path did not fail explicitly')
    # Confirm validators reject a missing repeat and deliberately invalid output.
    valid=check_case(binary,backend,'vadd',17,3001,0,2,device,cpu_reference)
    for bad in (valid[:-1],[dict(valid[0],verified=False),valid[1]]):
        try:
            validate(bad,backend,'vadd',17,3001,2,device)
        except ValueError:
            pass
        else:
            raise AssertionError('accepted incomplete/incorrect measurement')
    print('PASS: CLI bounds, exact verification, odd sizes, deterministic digests, unavailable/invalid rows',flush=True)


def host_info():
    model=None
    try:
        for line in Path('/proc/cpuinfo').read_text().splitlines():
            if line.startswith('model name'):
                model=line.split(':',1)[1].strip()
                break
    except OSError:
        pass
    return {'platform':platform.platform(),'machine':platform.machine(),'cpu_model':model,
            'logical_cpus_reported':os.cpu_count(),
            'affinity_cpus':len(os.sched_getaffinity(0)) if hasattr(os,'sched_getaffinity') else None,
            'cgroup_cpu_max':read_optional('/sys/fs/cgroup/cpu.max'),
            'cgroup_memory_max':read_optional('/sys/fs/cgroup/memory.max')}


def read_optional(path):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return None


def version(command):
    try:
        return subprocess.check_output(shlex.split(command)+['--version'],text=True,
                                       stderr=subprocess.STDOUT,timeout=10).splitlines()[:5]
    except (OSError,subprocess.SubprocessError):
        return None


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--binary',type=Path,default=ROOT/'build'/'idr-workload')
    ap.add_argument('--backend',choices=('cpu','cuda'),default='cpu')
    ap.add_argument('--cpu-reference',type=Path)
    ap.add_argument('--cuda-device',type=int,default=0)
    ap.add_argument('--smoke',action='store_true')
    ap.add_argument('--output',type=Path)
    ap.add_argument('--cc',default=os.environ.get('CC','cc'))
    ap.add_argument('--nvcc',default=os.environ.get('NVCC','nvcc'))
    args=ap.parse_args()
    checked(0<=args.cuda_device<=65535,'invalid CUDA device')
    binary=args.binary.resolve()
    ref=args.cpu_reference.resolve() if args.cpu_reference else None
    checked(args.backend!='cuda' or ref is not None,'CUDA requires --cpu-reference with the CPU-only binary')
    checked(args.backend!='cpu' or ref is None,'--cpu-reference applies to CUDA runs')
    info=probe(binary,args.backend,args.cuda_device)
    if ref:
        probe(ref,'cpu',0)
    smoke(binary,args.backend,args.cuda_device,ref)
    if args.smoke:
        return
    out=(args.output or ROOT/'build'/f'phase3a-{args.backend}').resolve()
    out.mkdir(parents=True,exist_ok=True)
    # Keep completed runs immutable: do not replace existing evidence silently.
    checked(not any((out/name).exists() for name in ('raw.jsonl','summary.json','manifest.json')),
            f'output already contains evidence: {out}; choose a new --output')
    rows=[]
    start=time.monotonic()
    for workload,sizes in SIZES.items():
        for size,seed in itertools.product(sizes,SEEDS):
            rows.extend(check_case(binary,args.backend,workload,size,seed,2,10,args.cuda_device,ref))
        print(f'Completed {workload} ({len(rows)} verified samples)',flush=True)
    expected={(w,n,s,r) for w,ns in SIZES.items() for n in ns for s in SEEDS for r in range(10)}
    actual={(r['workload'],r['size'],r['seed'],r['repeat']) for r in rows}
    checked(len(rows)==len(actual)==len(expected) and actual==expected,'incomplete or duplicate matrix')
    raw=out/'raw.jsonl'
    raw.write_text(''.join(json.dumps(r,sort_keys=True)+'\n' for r in rows))
    cells=[]
    for workload,sizes in SIZES.items():
        for size in sizes:
            seeds={seed:[r for r in rows if (r['workload'],r['size'],r['seed'])==(workload,size,seed)]
                   for seed in SEEDS}
            stats={}
            for m in METRICS:
                medians=[statistics.median(r[m] for r in seeds[s]) for s in SEEDS]
                stats[m]={'median_of_process_medians':statistics.median(medians),
                          'min_process_median':min(medians),'max_process_median':max(medians)}
            cells.append({'workload':workload,'size':size,'processes':len(SEEDS),
                          'repeats_per_process':10,'timings':stats})
    summary={'mode':'native','backend':args.backend,'samples':len(rows),'processes':27,
             'cells':cells,'raw_sha256':sha(raw),'gpu_measurement':args.backend=='cuda'}
    (out/'summary.json').write_text(json.dumps(summary,indent=2,allow_nan=False)+'\n')
    manifest={'mode':'native','backend':args.backend,'device':info,'host':host_info(),
              'base_commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
              'source_sha256':{f:sha(ROOT/f) for f in SOURCES},'binary_sha256':sha(binary),
              'cpu_reference_binary_sha256':sha(ref) if ref else None,
              'cc_version_reported':version(args.cc),'nvcc_version_reported':version(args.nvcc),
              'python':platform.python_version(),'sizes':SIZES,'seeds':SEEDS,'warmups_per_process':2,
              'repeats_per_process':10,'processes':27,'samples':len(rows),'raw_sha256':sha(raw),
              'wall_seconds':round(time.monotonic()-start,3)}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2,allow_nan=False)+'\n')
    print(f'PASS: {len(rows)} verified native {args.backend} measurements; SHA-256 {sha(raw)}',flush=True)


if __name__=='__main__':
    main()
