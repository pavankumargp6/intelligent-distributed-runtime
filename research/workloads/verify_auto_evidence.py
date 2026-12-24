"""Offline independent verifier for Phase 4B physical evidence."""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import statistics

CASES = [('vadd',1024,1),('matmul',256,1),('matmul',512,32)]
BACKENDS=('cpu','cuda')
POLICIES=('auto','cpu','cuda')


def require(condition,message):
    if not condition:
        raise ValueError(message)


def read_jsonl(path):
    return [json.loads(line) for line in path.read_text().splitlines()]


def key(row):
    return row['kind'],row['size'],row['repeats']


def verify(directory):
    cal=read_jsonl(directory/'calibration.jsonl')
    evaluation=read_jsonl(directory/'evaluation.jsonl')
    worker_records=read_jsonl(directory/'worker_records.jsonl')
    require(json.loads((directory/'status.json').read_text())=={'state':'passed','verified_tasks':27},'experiment status')
    profile=(directory/'profile.txt').read_text().splitlines()
    summary=json.loads((directory/'summary.json').read_text())
    probe=json.loads((directory/'gpu-probe.json').read_text())
    require(probe['backend']=='cuda' and probe['mode']=='native' and probe['device']==0,'CUDA probe missing')
    require(summary['mode']=='physical_native_calibration' and summary['verified_tasks']==27,'summary mode/count')
    require(len(cal)==18 and len(evaluation)==27,'incomplete raw counts')
    require({(key(r),r['backend'],r['seed']) for r in cal}==
            {(c,b,s) for c in CASES for b in BACKENDS for s in (4001,4002,4003)},'calibration grid')
    require({(key(r),r['policy'],r['seed']) for r in evaluation}==
            {(c,p,s) for c in CASES for p in POLICIES for s in (5001,5002,5003)},'evaluation grid')
    require(len({r['task_id'] for r in evaluation})==27,'duplicate evaluation task ID')
    require(len(worker_records)==sum(r['repeats'] for r in evaluation),'incomplete per-repeat outputs')
    for r in evaluation:
        observed=[x for x in worker_records if x['task_id']==r['task_id']]
        require(len(observed)==r['repeats'] and all(
            x['verified'] is True and x['contract']==1 and x['digest']==r['digest'] and
            x['workload']==r['kind'] and x['size']==r['size'] and x['seed']==r['seed'] and
            x['backend']==r['backend'] and x['repeat']==i
            for i,x in enumerate(observed)), 'worker records do not match reported task')
    by_cal=defaultdict(list)
    by_eval=defaultdict(list)
    for r in cal:
        require(all(r[f]>=0 for f in ('residual_ns','compute_ns','transfer_ns','setup_ns')) and
                r['wall_ns']==r['residual_ns']+r['compute_ns']+r['transfer_ns'] and r['wall_ns']>0,
                'invalid timing accounting')
        require(r['backend']!='cpu' or r['transfer_ns']==0,'CPU transfer nonzero')
        by_cal[(key(r),r['seed'])].append(r)
    for r in evaluation:
        require(r['verified'] is True and r['latency_ns']>0 and
                r['backend'] in BACKENDS and r['worker']==(1 if r['backend']=='cpu' else 2),
                'invalid evaluation task')
        by_eval[(key(r),r['seed'])].append(r)
    require(all(len({r['digest'] for r in rows})==1 for rows in by_cal.values()),'calibration digest mismatch')
    require(all(len({r['digest'] for r in rows})==1 for rows in by_eval.values()),'evaluation digest mismatch')
    reconstructed=['IDR_AUTO_PROFILE_V1']
    reports=[]
    for c in CASES:
        score={}
        for b in BACKENDS:
            rows=[r for r in cal if key(r)==c and r['backend']==b]
            parts=[round(statistics.median(r[f] for r in rows)/1000)
                   for f in ('residual_ns','compute_ns','transfer_ns')]
            reconstructed.append(f'{c[0]} {c[1]} 0 {c[2]} {b} '+' '.join(map(str,parts)))
            score[b]=sum(parts)
        preferred=min(score,key=lambda x:(score[x],x!='cpu'))
        group=[r for r in evaluation if key(r)==c]
        require(all(r['backend']==(preferred if r['policy']=='auto' else r['policy']) for r in group),
                'auto or explicit policy selected wrong idle backend')
        med={p:statistics.median(r['latency_ns'] for r in group if r['policy']==p)/1e6 for p in POLICIES}
        pairs={r['seed']:{p:next(x['latency_ns'] for x in group if x['seed']==r['seed'] and x['policy']==p)
                           for p in POLICIES} for r in group}
        paired={b:statistics.median(t['auto']/t[b] for t in pairs.values()) for b in BACKENDS}
        reports.append(dict(kind=c[0],size=c[1],repeats=c[2],score_us=score,selected=preferred,
                            median_client_ms=med,median_paired_auto_over_baseline=paired))
    require(profile==reconstructed,'profile does not reproduce from raw calibration')
    summary_cells=summary['cells']
    require(len(summary_cells)==len(reports) and all(
        key(a)==key(b) and a['score_us']==b['score_us'] and a['auto_backend']==b['selected'] and
        a['median_client_ms']==b['median_client_ms'] for a,b in zip(summary_cells,reports)),
        'summary disagrees with raw data')
    return dict(gpu=probe['name'],calibration_processes=len(cal),evaluation_tasks=len(evaluation),
                matched_calibration_pairs=len(by_cal),matched_evaluation_triplets=len(by_eval),
                cells=reports,sha256={p.name:hashlib.sha256(p.read_bytes()).hexdigest()
                                       for p in sorted(directory.iterdir()) if p.is_file() and p.name!='verified-summary.json'})


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('directory',type=Path); args=ap.parse_args()
    result=verify(args.directory)
    print(json.dumps(result,indent=2,sort_keys=True))
