#!/usr/bin/env python3
"""Fast tests for the Kubernetes-only IPv4/worker-identity adapter."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "packaging/kubernetes/worker-entrypoint.sh"


class WorkerEntrypointTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        directory = Path(self.temp.name)
        self.env = {
            "PATH": f"{directory}:{os.environ['PATH']}",
            "IDR_COORDINATOR_SERVICE": "idr-coordinator",
            "IDR_WORKER_POD_NAME": "idr-workers-0",
            "IDR_TEST_DNS_CALLS": str(directory / "calls"),
            "IDR_TEST_DNS_FAILS": "0",
        }
        # Reproduce getent's duplicate SOCK_STREAM/SOCK_DGRAM results
        # and validate that the wrapper uses the Service, not Pod DNS.
        self.stub(directory, "getent", """
test "$1" = ahostsv4 && test "$2" = idr-coordinator || exit 2
count=0
if [ -f "$IDR_TEST_DNS_CALLS" ]; then read -r count < "$IDR_TEST_DNS_CALLS"; fi
count=$((count + 1))
echo "$count" > "$IDR_TEST_DNS_CALLS"
[ "$count" -gt "$IDR_TEST_DNS_FAILS" ] || exit 2
printf '10.96.0.15 STREAM idr-coordinator\n10.96.0.15 DGRAM idr-coordinator\n'
""")
        self.stub(directory, "worker_agent", 'printf "%s|%s\n" "$1" "$IDR_COORDINATOR_HOST"')
        self.stub(directory, "sleep", "exit 0")

    @staticmethod
    def stub(directory, name, body):
        path = directory / name
        path.write_text("#!/bin/sh\nset -eu\n" + body + "\n", encoding="utf-8")
        path.chmod(0o755)

    def invoke(self, **env):
        return subprocess.run(
            ["sh", str(SCRIPT)], env={**self.env, **env},
            text=True, capture_output=True, timeout=10,
        )

    def test_stable_ids(self):
        for ordinal, worker in [(0, 1), (1, 2), (8, 9), (31, 32)]:
            with self.subTest(ordinal=ordinal):
                result = self.invoke(IDR_WORKER_POD_NAME=f"idr-workers-{ordinal}")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.strip(), f"{worker}|10.96.0.15")

    def test_gpu_ids_are_disjoint(self):
        for ordinal, worker in [(0, 33), (1, 34), (31, 64)]:
            result = self.invoke(IDR_WORKER_POD_NAME=f"idr-gpu-workers-{ordinal}", IDR_K8S_WORKER_POOL="cuda")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), f"{worker}|10.96.0.15")

    def test_invalid_pool(self):
        result = self.invoke(IDR_K8S_WORKER_POOL="gpu")
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")

    def test_invalid_ids(self):
        for name in ["idr-workers-x", "idr-workers-", "idr-workers-01",
                     "idr-workers-32", "idr-workers-9999999999999999"]:
            with self.subTest(name=name):
                result = self.invoke(IDR_WORKER_POD_NAME=name)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")

    def test_missing_service(self):
        result = self.invoke(IDR_COORDINATOR_SERVICE="")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "")

    def test_delayed_dns(self):
        result = self.invoke(IDR_TEST_DNS_FAILS="2")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), "1|10.96.0.15")
        self.assertEqual(Path(self.env["IDR_TEST_DNS_CALLS"]).read_text().strip(), "3")

    def test_bounded_dns_failure(self):
        result = self.invoke(IDR_TEST_DNS_FAILS="100")
        self.assertEqual(result.returncode, 1)
        self.assertIn("did not resolve", result.stderr)
        self.assertEqual(Path(self.env["IDR_TEST_DNS_CALLS"]).read_text().strip(), "60")
        self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
