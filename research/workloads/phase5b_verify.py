"""Offline validation of archived Phase 5B successful cells (no native execution)."""
import argparse
from collections import Counter
import json
from pathlib import Path
import tempfile
import zipfile

from phase5b_experiment import replay, sha
from runtime_smoke import checked


def read_rows(path):
    return [json.loads(line) for line in path.read_text().splitlines()]


def verify_cell(folder, jobs_ref, policy, seed, expected_jobs=None):
    status=json.loads((folder/'status.json').read_text())
    checked(status['state']=='passed','nonpassing archived cell')
    rows=read_rows(folder/'evaluation.jsonl')
    records=read_rows(folder/'worker_records.jsonl')
    events=read_rows(folder/'events.jsonl')
    admissions=read_rows(folder/'admissions.jsonl')
    checked(len(rows)==status['tasks']==len(admissions),'task/admission count')
    checked(len({r['task_id'] for r in rows})==len(rows),'duplicate task')
    checked(len({r['seed'] for r in rows})==len(rows),'duplicate input')
    if expected_jobs is not None:
        checked({(r['seed'],r['kind'],r['size'],r['repeats']) for r in rows}==
                {(r['seed'],r['kind'],r['size'],r['repeats']) for r in expected_jobs},
                'manifest mismatch')
    checked({a['task_id'] for a in admissions}=={r['task_id'] for r in rows},'admission correlation')
    checked(all(a['scheduled_ns']<=a['submit_start_ns']<=a['submit_ack_ns'] for a in admissions),
            'invalid client admission timing')
    by_task={r['task_id']:r for r in rows}
    ev_counts=Counter((e['task'],e['event']) for e in events)
    checked(len(events)==2*len(rows) and all(ev_counts[(tid,key)]==1
            for tid in by_task for key in ('auto_forecast','auto_observation')),'event cardinality')
    for e in events:
        r=by_task[e['task']]
        checked(e['worker']==r['worker'] and e['backend']==r['backend'],'event correlation')
        if e['event']=='auto_observation':
            checked(e['attempt']==1 and e['state']==2 and e['exit']==0 and
                    all(e[k]==r[k] for k in ('submitted_us','finished_us','service_us','queue_us')),
                    'terminal result mismatch')
    rec_by_seed={}
    for w in records: rec_by_seed.setdefault(w['seed'],[]).append(w)
    checked(set(rec_by_seed)=={r['seed'] for r in rows},'extra/missing repeat rows')
    for row in rows:
        ref=jobs_ref[row['seed']]
        rr=rec_by_seed[row['seed']]
        checked(row['verified'] and row['digest']==ref['digest'] and len(rr)==row['repeats'],
                'reference/count mismatch')
        checked(all(w['verified'] and w['digest']==ref['digest'] and
                    w['backend']==row['backend'] and w['workload']==row['kind'] and
                    w['size']==row['size'] for w in rr) and
                sorted(w['repeat'] for w in rr)==list(range(row['repeats'])),'repeat mismatch')
        if policy.startswith('forced-'):
            checked(row['backend']==policy[7:],'forced routing mismatch')
    if (folder/'decisions.jsonl').is_file():
        result=replay(folder/'decisions.jsonl',policy,seed,rows)
        checked(all(status[k]==v for k,v in result.items()),'replay summary mismatch')
    else:
        checked(folder.name.endswith('-trace-off'),'unexpected missing trace')
    return dict(tasks=len(rows),repeats=len(records),cpu=sum(r['backend']=='cpu' for r in rows),
                cuda=sum(r['backend']=='cuda' for r in rows),scans=status.get('scans',0))


def verify(root):
    totals={}
    for mode in ('pilot','holdout'):
        study=root/mode
        if not study.exists(): continue
        st=json.loads((study/'status.json').read_text())
        checked(sha(study/'manifest.json')==st['manifest_sha256'] and
                sha(study/'profile.txt')==st['profile_sha256'],'manifest/profile digest mismatch')
        manifest=json.loads((study/'manifest.json').read_text())
        names=[f"{c['seed']}-{c['regime']}-{c['policy']}" for c in manifest]
        checked(names==st['planned'] and len(set(names))==len(names),'manifest identity')
        checked(st['attempted']==names[:len(st['attempted'])] and
                st['completed']==st['attempted'][:len(st['completed'])],'non-prefix or lost failures')
        totals[mode]=dict(planned=len(names),attempted=len(st['attempted']),
                         completed=len(st['completed']),state=st['state'],evaluation=Counter(),calibration=Counter(),trace_off=Counter())
        for name,c in zip(names,manifest):
            if name not in st['completed']: continue
            ref={r['seed']:r for r in read_rows(study/f"references-{c['seed']}.jsonl")}
            totals[mode]['evaluation'].update(verify_cell(study/name,ref,c['policy'],c['seed'],c['jobs']))
            if (study/(name+'-trace-off')).exists():
                totals[mode]['trace_off'].update(verify_cell(study/(name+'-trace-off'),ref,c['policy'],c['seed'],c['jobs']))
        ref={r['seed']:r for r in read_rows(study/'calibration_references.jsonl')}
        for b in ('cpu','cuda'):
            totals[mode]['calibration'].update(verify_cell(study/('calibration-'+b),ref,'forced-'+b,15000))
    return totals


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('archive',type=Path)
    a=p.parse_args()
    with tempfile.TemporaryDirectory(prefix='idr5b-verify-') as directory:
        root=Path(directory)
        with zipfile.ZipFile(a.archive) as z:
            checked(z.testzip() is None,'ZIP CRC mismatch')
            for member in z.namelist():
                checked((root/member).resolve().is_relative_to(root),'unsafe archive path')
            z.extractall(root)
        print(json.dumps(verify(root),indent=2,sort_keys=True))


if __name__=='__main__':
    main()
