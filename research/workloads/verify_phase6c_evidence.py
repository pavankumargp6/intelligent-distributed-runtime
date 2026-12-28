"""Independently verify Phase 6C gate logs, controls and complete replay artifacts.

A verified artifact may contain failed gates. The verifier never promotes them
to passing gates. The optional --partial mode is for an interrupted run only.
"""
import argparse
from collections import Counter
import hashlib
import json
from io import BytesIO
from pathlib import Path
import subprocess
import tempfile
import zipfile

from auto_concurrent_experiment import POLICIES, TRACE_SEEDS, fields
from phase6a_audit import NATIVE_GATES
from phase6c_auto_control import SEEDS, PATHS, verify_events
from phase6b_concurrency import SEEDS as FORCED_SEEDS
from phase6c_extra_cpu import TARGETS
from verify_concurrent_evidence import require, rows, verify

BASE = 'e0edfb89d16192bc2d88781501eba0380825ade1'
LOCAL_BASE = '2ec48907ed05892144f566abe1628e9ac922ffb7'
TREE = '29af14d366df08426b6915d4934ce5c9bd7c7a10'
DIFF_SHA = 'd66eadff32adf1fc96b3e1feffcf5a0a64eb59cb93cba718f0228833243e8821'
ROOT = Path(__file__).resolve().parents[2]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def unpack(z, d):
    require(z.testzip() is None, 'archive CRC')
    names = [i.filename for i in z.infolist()]
    require(len(names) == len(set(names)), 'duplicate archive member')
    for name in names:
        p = Path(name)
        require(not p.is_absolute() and '..' not in p.parts, 'unsafe archive member')
    z.extractall(d)


def controls(d, cpu, native):
    probe = None
    if native:
        probe = json.loads((d/'probe.json').read_text())
        require(probe['mode']=='native' and probe['backend']=='cuda' and
                probe['device']==0, 'physical CUDA probe')
    grid = [(s,p,h) for s in (SEEDS if native else SEEDS[:1])
            for p in POLICIES for h in PATHS]
    require({p.name for p in d.glob('*.json')} ==
            ({f'{s}-{p}-{h}{suffix}.json' for s,p,h in grid
              for suffix in ('','-coordinator')} | ({'probe.json'} if native else set())),
            'controlled grid completeness')
    results = []
    for seed, policy, path in grid:
        stem=f'{seed}-{policy}-{path}'
        r=json.loads((d/(stem+'.json')).read_text())
        log=json.loads((d/(stem+'-coordinator.json')).read_text())
        a,b=r['cpu_task'],r['cuda_task']
        require((r['seed'],r['policy'],r['path'],r['mode']) ==
                (seed,policy,path,'native-cuda' if native else 'cpu-control') and
                r['gpu_completed_before_cpu_release'] is native and
                (b is not None and a!=b if native else b is None),'control identity')
        events=[dict(event=x['event'],**fields(x)) for x in log
                if x['event'] in ('auto_forecast','auto_observation')]
        require(events==r['auto_events'],'independent event extraction')
        require(verify_events(events,a,b,policy)==r['overlap_us'],'overlap/model replay')
        want_dispatch=[f'Dispatched task {a} to worker 1.'] + (
            [f'Dispatched task {b} to worker 2.'] if native else [])
        want_results=([f'Result: task={b} worker=2 exit=0 state=2'] if native else []) + [
            f'Result: task={a} worker=1 exit=0 state=2']
        require([(x['event'],x['msg']) for x in log if x['event'] in
                 ('task_dispatched','task_result')]==
                [('task_dispatched',m) for m in want_dispatch]+
                [('task_result',m) for m in want_results], 'coordinator dispatch/result order')
        require(r['results']==want_results,'result order')
        want_event=(['worker=1','worker=2'] if native else ['worker=1']) if path=='event' else []
        require(r['dispatch']==want_event==[x['msg'] for x in log if x['event']=='event_wait_dispatch'],
                'event dispatch')
        specs=[('cpu','reduce',65537)]+([('cuda','matmul',33)] if native else [])
        require(set(r['records'])==set(r['expected'])=={x[0] for x in specs},'record grid')
        for backend,kind,size in specs:
            row=r['records'][backend]
            ref=json.loads(subprocess.check_output([str(cpu),'cpu',kind,str(size),str(seed),'0','1'],
                                                   text=True,timeout=10))
            require(row['contract']==1 and row['mode']=='native' and
                    row['backend']==backend and row['seed']==seed and row['repeat']==0 and
                    row['workload']==kind and row['size']==size and row['verified'] is True and
                    ref['verified'] is True and row['digest']==ref['digest']==r['expected'][backend],
                    'independent digest')
        results.append(dict(seed=seed,policy=policy,path=path,overlap_us=r['overlap_us'],digests=r['expected']))
    return dict(grid=len(results),records=sum(len(r['digests']) for r in results),probe=probe,cases=results)


def forced_controls(d, cpu):
    probe=json.loads((d/'probe.json').read_text())
    require(probe['mode']=='native' and probe['backend']=='cuda' and probe['device']==0,
            'forced control physical GPU')
    require({p.name for p in d.glob('*.json')}=={'probe.json'}|
            {f'{s}{suffix}.json' for s in FORCED_SEEDS for suffix in ('','-coordinator')},
            'forced controls grid')
    for seed in FORCED_SEEDS:
        r=json.loads((d/f'{seed}.json').read_text())
        log=json.loads((d/f'{seed}-coordinator.json').read_text())
        a,b=r['cpu_task'],r['cuda_task']
        require(r['seed']==seed and r['mode']=='native-cuda' and a!=b and
                r['gpu_completed_before_cpu_release'] is True,'forced control identity')
        dispatch=[f'Dispatched task {a} to worker 1.',f'Dispatched task {b} to worker 2.']
        results=[f'Result: task={b} worker=2 exit=0 state=2',f'Result: task={a} worker=1 exit=0 state=2']
        require([(x['event'],x['msg']) for x in log if x['event'] in ('task_dispatched','task_result')]==
                [('task_dispatched',m) for m in dispatch]+[('task_result',m) for m in results] and
                r['results']==results and r['dispatch']==['worker=1','worker=2']==[
                    x['msg'] for x in log if x['event']=='event_wait_dispatch'],'forced control order')
        require(set(r['records'])==set(r['expected'])=={'cpu','cuda'},'forced control record grid')
        for backend,kind,size in [('cpu','reduce',65537),('cuda','matmul',33)]:
            row=r['records'][backend]
            ref=reference(cpu,kind,size,seed)
            require(row['contract']==1 and row['mode']=='native' and row['backend']==backend and
                    row['seed']==seed and row['repeat']==0 and row['workload']==kind and
                    row['size']==size and row['verified'] is True and
                    row['digest']==r['expected'][backend]==ref,'forced control digest')
    return dict(grid=len(FORCED_SEEDS),records=2*len(FORCED_SEEDS),probe=probe)


def reference(cpu,kind,size,seed):
    ref=json.loads(subprocess.check_output([str(cpu),'cpu',kind,str(size),str(seed),'0','1'],
                                           text=True,timeout=10))
    require(ref['mode']=='native' and ref['backend']=='cpu' and ref['verified'] is True,
            'CPU reference computation')
    return ref['digest']


def replay(d, gates, root, strict_name, diagnostic_name, cpu, event=False):
    result=verify(d,diagnose_overlap=True)
    expected=json.loads((root/(diagnostic_name+'.log')).read_text().split('\n',1)[1])
    require(result==expected,'diagnostic replay')
    try:
        verify(d)
    except ValueError as exc:
        require(str(exc)=='no observed simultaneous worker occupancy','unexpected strict error')
        strict=False
    else:
        strict=True
    require(strict==result['concurrency_gate_passed']==gates[strict_name]['passed']==
            gates[diagnostic_name]['passed'],'strict result consistency')
    refs=rows(d/'references.jsonl')+rows(d/'calibration.jsonl')
    distinct={}
    for r in refs:
        key=(r['kind'],r['size'],r['seed'])
        if key not in distinct:
            distinct[key]=reference(cpu,*key)
        require(r['digest']==distinct[key],'independent natural reference digest')
    if event:
        status=json.loads((d/'status.json').read_text())
        require(status['protocol']=='event-one-shot-6c','event protocol identity')
        evaluation=rows(d/'evaluation.jsonl')
        for seed in TRACE_SEEDS:
            for policy in POLICIES:
                group=[r for r in evaluation if (r['trace_seed'],r['policy'])==(seed,policy)]
                path=rows(d/f'path-{seed}-{policy}.jsonl')
                require(Counter(x['msg'] for x in path if x['event']=='dispatch')==
                        Counter('worker='+str(r['worker']) for r in group) and
                        len([x for x in path if x['event']=='result'])==len(group) and
                        len(path)==2*len(group),'event dispatch/result evidence')
                terminals=[fields(x) for x in path if x['event']=='result']
                require(Counter(x['task_id'] for x in terminals)==Counter(r['task_id'] for r in group) and
                        all(x['epoch']>0 and x['state']==2 and x['exit']==0 for x in terminals),
                        'event terminal identity/state')
    return {k:result[k] for k in ('bursts','overlap_bursts','tasks','records','updates',
                                  'concurrency_gate_passed')} | {
        'zero_overlap':[r for r in result['per_burst'] if r['overlap_us']==0],
        'recomputed_reference_digests':len(distinct)}


def audit(d,cpu,partial=False):
    s=json.loads((d/'status.json').read_text())
    native=s['mode']=='native-cuda'
    require(s['phase']=='6C' and s['tree']==TREE and
            (s['base']==BASE if native else s['base']==LOCAL_BASE),'source identity')
    if native:
        require(sha((d/'candidate.diff').read_bytes())==DIFF_SHA,'candidate diff')
    names=['compiler','clean','build','controlled-auto-cpu','regression','metrics-isolation',
           'analysis-unit','checksums-phase5c','checksums-phase6a','checksums-phase6b',
           'raw-replay','phase6b-evidence','aggregate-replay','asan','ubsan']
    if native:
        names+=['gpu-info','nvcc','native-concurrency','controlled-auto-native','event-replay',
                'event-strict','event-diagnostic',*NATIVE_GATES,'historical-diagnostic',
                'memcheck-vadd','memcheck-reduce','memcheck-matmul']
    gates={g['gate']:g for g in s['gates']}
    require(len(gates)==len(s['gates']) and set(gates)<=set(names),'gate identity')
    if not partial:
        require(set(gates)==set(names) and s['state'] in ('passed','failed'),'complete gate grid')
    for name,g in gates.items():
        log=(d/(name+'.log')).read_bytes()
        require(sha(log)==g['log_sha256'],'log hash: '+name)
        markers={'controlled-auto-cpu':b'PASS: all 8 controlled auto-placement cases',
                 'controlled-auto-native':b'PASS: all 24 controlled auto-placement cases',
                 'native-concurrency':b'PASS: all 3 controlled event-path cases',
                 'regression':b'All tests passed.',
                 'metrics-isolation':b'PASS: four concurrent isolated metrics fixtures',
                 'analysis-unit':b'OK',
                 'phase6b-evidence':b'PASS: retained evidence replay',
                 'aggregate-replay':b'PASS: complete compact matrix'}
        if name.startswith('memcheck-'):
            markers[name]=b'ERROR SUMMARY: 0 errors'
        require(g['passed']==(g['exit_code']==0 and
                             (name not in markers or markers[name] in log) and
                             (name!='build' or g['warnings']==0)),'gate verdict: '+name)
        role={'test-auto-adaptive-native':'historical-strict','historical-diagnostic':'historical-diagnostic',
              'event-strict':'event-strict','event-diagnostic':'event-diagnostic'}.get(name,'acceptance')
        require(g['role']==role,'gate role: '+name)
    passed=lambda name: name in gates and gates[name]['passed']
    failures=sorted(name for name,g in gates.items() if not g['passed'])
    if not partial:
        require(s['acceptance_passed']==all(g['passed'] for g in gates.values() if g['role']=='acceptance') and
                s['strict_observations_passed']==all(g['passed'] for g in gates.values() if g['role']!='acceptance') and
                (s['state']=='passed') == (not failures),'combined verdict')
    out=dict(base=s['base'],tree=s['tree'],mode=s['mode'],state=s['state'],
             gates=len(gates),expected_gates=len(names),passed=len(gates)-len(failures),failures=failures,
             missing=sorted(set(names)-set(gates)),
             regression_skips=gates.get('regression',{}).get('skip_lines',[]),
             acceptance_passed=s.get('acceptance_passed'),strict_observations_passed=s.get('strict_observations_passed'),
             gate_details=list(gates.values()))
    if passed('controlled-auto-cpu'):
        out['cpu_controls']=controls(d/'controlled-auto-cpu',cpu,False)
    if passed('native-concurrency'):
        out['forced_controls']=forced_controls(d/'native-concurrency',cpu)
    if passed('controlled-auto-native'):
        out['native_controls']=controls(d/'controlled-auto-native',cpu,True)
    if native and passed('event-replay') and {'event-strict','event-diagnostic'}<=gates.keys():
        out['event_replay']=replay(d/'event-replay',gates,d,'event-strict','event-diagnostic',cpu,True)
    if native and 'historical-diagnostic' in gates:
        data=(d/'phase4c-replay.zip').read_bytes()
        require(sha(data)==s['historical_archive_sha256'],'historical archive hash')
        with tempfile.TemporaryDirectory() as tmp,zipfile.ZipFile(BytesIO(data)) as z:
            unpack(z,Path(tmp))
            out['historical_replay']=replay(Path(tmp)/'phase4c-native',gates,d,
                                            'test-auto-adaptive-native','historical-diagnostic',cpu)
    return out


def extra_audit(path, base):
    with zipfile.ZipFile(path) as z:
        require(z.testzip() is None,'supplement archive CRC')
        status=json.loads(z.read('status.json'))
        require(status['base']==base and status['tree']==TREE,'supplement source')
        require(sha(z.read('phase6c_extra_cpu.py'))==
                sha((ROOT/'research/workloads/phase6c_extra_cpu.py').read_bytes()),
                'supplement harness identity')
        require(tuple(g['gate'] for g in status['gates'])==TARGETS,'supplement gate grid')
        for g in status['gates']:
            require(g['passed']==(g['exit_code']==0) and
                    g['log_sha256']==sha(z.read(g['gate']+'.log')),'supplement gate verdict/hash')
        failed=[g['gate'] for g in status['gates'] if not g['passed']]
        require((status['state']=='passed')==(not failed),'supplement overall state')
        return dict(base=base,tree=TREE,gates=len(TARGETS),passed=len(TARGETS)-len(failed),
                    failures=failed,state=status['state'],gate_details=status['gates'],
                    archive_sha256=sha(path.read_bytes()))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('evidence',type=Path)
    p.add_argument('--cpu',type=Path,default=ROOT/'build/idr-workload')
    p.add_argument('--output',type=Path)
    p.add_argument('--extra',type=Path,help='optional standalone CPU integration archive')
    p.add_argument('--partial',action='store_true',help='verify completed gates of interrupted audit')
    a=p.parse_args()
    if a.evidence.is_dir():
        result=audit(a.evidence,a.cpu.resolve(),a.partial)
    else:
        with tempfile.TemporaryDirectory() as tmp,zipfile.ZipFile(a.evidence) as z:
            unpack(z,Path(tmp))
            result=audit(Path(tmp),a.cpu.resolve(),a.partial)
            result['archive_sha256']=sha(a.evidence.read_bytes())
    if a.extra:
        result['supplemental_cpu_integrations']=extra_audit(a.extra,result['base'])
    formatted=json.dumps(result,indent=2,sort_keys=True)+'\n'
    if a.output: a.output.write_text(formatted)
    print(formatted,end='')
    print('PASS: completed evidence replay (not a release-gate verdict)')


if __name__=='__main__':
    main()
