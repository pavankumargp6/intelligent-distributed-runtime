"""Isolated protocol/HTTP regression fixture; no persisted default-WAL state."""
import argparse
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'research/workloads'))
from runtime_smoke import checked, stop
from auto_concurrent_experiment import wait_until


def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('protocol', 'http'))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='idr-metrics-') as tmp:
        d = Path(tmp)
        runtime = port()
        http = 0
        if args.mode == 'http':
            override = os.environ.get('IDR_METRICS_TEST_PORT')
            if override is not None:
                checked(re.fullmatch(r'[1-9][0-9]{0,4}', override) and
                        int(override) <= 65535 and int(override) != 5001,
                        'invalid IDR_METRICS_TEST_PORT (use 1..65535 except 5001)')
                http = int(override)
            else:
                http = port()
            while runtime == http:
                runtime = port()
        env = {k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
        env.update(IDR_INSECURE='1', IDR_BIND_ADDR='127.0.0.1',
                   IDR_PORT=str(runtime), IDR_COORDINATOR_HOST='127.0.0.1',
                   IDR_COORDINATOR_PORT=str(runtime), IDR_METRICS_PORT=str(http),
                   IDR_WAL_PATH=str(d/'wal'), IDR_HA_ENABLED='0',
                   IDR_ALLOWED_COMMANDS='echo')
        procs = []
        def start(name, *argv):
            with (d/f'{name}.log').open('w') as log:
                p = subprocess.Popen(list(map(str, argv)), cwd=d, env=env,
                                     stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            procs.append(p)
        def client(name, *argv):
            p = subprocess.run([str(ROOT/'build'/name), *map(str, argv)], cwd=d, env=env,
                               capture_output=True, text=True, timeout=5)
            checked(p.returncode == 0, p.stdout + p.stderr)
            return p.stdout
        def ready():
            try:
                with socket.create_connection(('127.0.0.1', runtime), timeout=.2):
                    return True
            except OSError:
                return False
        def counts():
            reply = client('client_metrics')
            m = re.search(r'^METRICS_REPLY\|(.+)$', reply, re.M)
            checked(m, 'missing METRICS_REPLY: '+reply)
            fields = dict(x.split('=', 1) for x in m[1].split('|'))
            return {k:int(fields[k]) for k in ('submitted','completed','failed','timed_out','unknown')}
        zero = dict(submitted=0, completed=0, failed=0, timed_out=0, unknown=0)
        try:
            start('coordinator', ROOT/'build/runtime_server')
            wait_until(ready, procs, 10, 'coordinator readiness')
            if args.mode == 'protocol':
                checked(counts() == zero, 'initial counters not zero')
                start('worker', ROOT/'build/worker_agent', 1)
                wait_until(lambda: 'worker_registered' in (d/'worker.log').read_text(), procs, 15, 'worker registration')
                ack = client('client_submit', 'echo', 'test')
                checked(re.search(r'SUBMIT_ACK\|\d+\|[01]', ack), 'no submit ack')
                want = dict(zero, submitted=1, completed=1)
                wait_until(lambda: counts() == want, procs, 15, 'exact final counters')
                print('PASS: initial zero and exactly one submitted/completed; no failed/timed_out/unknown', flush=True)
            else:
                url = f'http://127.0.0.1:{http}/api/metrics'
                # No proxy or inherited IDR settings can redirect these requests.
                opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
                def request(method):
                    with opener.open(urllib.request.Request(url, method=method), timeout=5) as r:
                        checked(r.status == 200, 'non-200 HTTP response')
                        return json.load(r)
                def http_ready():
                    try:
                        return request('GET')
                    except OSError:
                        return False
                data = wait_until(http_ready, procs, 10, 'HTTP readiness')
                checked(all(data.get(k) == v for k,v in zero.items()), f'initial HTTP counters: {data}')
                request('POST')
                checked(all(p.poll() is None for p in procs), 'coordinator exited')
                print('PASS: HTTP GET exact zero counters and POST 200; coordinator alive', flush=True)
            print(f'===== metrics {args.mode} test: PASS (runtime={runtime}, http={http}) =====')
        except Exception:
            for log in d.glob('*.log'):
                print(log.name, log.read_text(errors='replace')[-4000:], file=sys.stderr)
            raise
        finally:
            for p in reversed(procs):
                stop(p)


if __name__ == '__main__':
    main()
