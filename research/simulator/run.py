"""Run from repository root. Outputs go to build/ only."""
import csv, io, statistics, subprocess
from pathlib import Path

out = Path('build')
out.mkdir(exist_ok=True)
exe = out / 'idr-sim'
subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror','-Isrc',
                'research/simulator/sim.c','src/device_cost.c','-o',exe],check=True)

def run(n, seeds):
    return subprocess.check_output([exe],input=f'{n} {seeds}\n',text=True)

small = run(1, 1)
assert small == run(1, 1)
rows = list(csv.DictReader(io.StringIO(small)))
assert len(rows)==30 and all(r['maxwait_us']=='0' and r['span_us']==r['p99_us'] for r in rows)
assert rows[0]['cpu_util']=='1.000000' and rows[3]['gpu_util']=='1.000000'
assert run(500,2)==run(500,2)
raw = run(10000,30)
(out/'sim.csv').write_text(raw)
values = {}
for r in csv.DictReader(io.StringIO(raw)):
    assert int(r['p95_us']) <= int(r['p99_us']) <= int(r['span_us'])
    values[r['workload'],r['policy'],int(r['seed'])] = int(r['p95_us'])
assert len(values)==900
print('Workload: paired adaptive minus static EFT p95 (us), mean and nominal 95% t interval')
for w in '01234':
    delta = [values[w,'adaptive',s]-values[w,'static_eft',s] for s in range(1,31)]
    m = statistics.mean(delta)
    h = 2.04523*statistics.stdev(delta)/30**0.5
    print(f'{w}: {m:.2f} [{m-h:.2f}, {m+h:.2f}]')
