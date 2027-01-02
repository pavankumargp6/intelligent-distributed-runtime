"""Validate inference chart structure and fail-closed values using real Helm."""
import subprocess
import unittest
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[1]
CHART = str(ROOT / "packaging/helm/idr-inference")
PIN = "a" * 64


def invoke(*args, valid=True):
    p = subprocess.run(["helm", *args], text=True, capture_output=True, timeout=20)
    if valid and p.returncode:
        raise AssertionError(p.stderr)
    if not valid and not p.returncode:
        raise AssertionError("expected Helm failure")
    return p


def values():
    return ["--set-string", "checkpoint.configMap=model-a",
            "--set-string", f"checkpoint.sha256={PIN}"]


def render(*args):
    output = invoke("template", "idr-serve", CHART, *values(), *args).stdout
    return {obj["kind"]: obj for obj in yaml.safe_load_all(output) if obj}


class ChartTests(unittest.TestCase):
    def test_cpu_rollout_and_pinned_mount(self):
        d = render()
        self.assertEqual(set(d), {"Deployment", "Service", "NetworkPolicy"})
        spec = d["Deployment"]["spec"]
        self.assertEqual(spec["strategy"], {"type": "RollingUpdate", "rollingUpdate":
                                             {"maxUnavailable": 0, "maxSurge": 1}})
        self.assertEqual(spec["replicas"], 1)
        pod = spec["template"]["spec"]
        c = pod["containers"][0]
        self.assertEqual(c["command"], ["python3", "/app/service.py"])
        args = dict(zip(c["args"][::2], c["args"][1::2]))
        self.assertEqual(args["--backend"], "cpu")
        self.assertEqual(args["--listen-address"], "0.0.0.0")
        self.assertEqual(args["--checkpoint"], "/model/model.idr")
        self.assertEqual(args["--checkpoint-sha256"], PIN)
        self.assertNotIn("--seed", args)
        self.assertEqual(args["--deadline-ms"], "15000")
        self.assertEqual(spec["template"]["metadata"]["annotations"]["idr.example/model-sha256"], PIN)
        self.assertEqual(pod["volumes"][0]["configMap"],
                         {"name": "model-a", "optional": False,
                          "items": [{"key": "model.idr", "path": "model.idr"}]})
        self.assertTrue(c["volumeMounts"][0]["readOnly"])
        self.assertNotIn("nvidia.com/gpu", c["resources"]["requests"])

    def test_cuda_recreate_and_exact_gpu_request(self):
        d = render("--set", "backend=cuda", "--set", "replicas=2")
        spec = d["Deployment"]["spec"]
        self.assertEqual(spec["strategy"], {"type": "Recreate"})
        self.assertEqual(spec["replicas"], 2)
        c = spec["template"]["spec"]["containers"][0]
        args = dict(zip(c["args"][::2], c["args"][1::2]))
        self.assertEqual(args["--backend"], "cuda")
        for kind in ["requests", "limits"]:
            self.assertEqual(c["resources"][kind]["nvidia.com/gpu"], "1")

    def test_security_network_and_health(self):
        d = render()
        dep = d["Deployment"]["spec"]
        pod = dep["template"]["spec"]
        c = pod["containers"][0]
        self.assertFalse(pod["automountServiceAccountToken"])
        self.assertFalse(pod["enableServiceLinks"])
        self.assertTrue(pod["securityContext"]["runAsNonRoot"])
        self.assertEqual(pod["securityContext"]["seccompProfile"]["type"], "RuntimeDefault")
        self.assertTrue(c["securityContext"]["readOnlyRootFilesystem"])
        self.assertFalse(c["securityContext"]["allowPrivilegeEscalation"])
        self.assertEqual(c["securityContext"]["capabilities"]["drop"], ["ALL"])
        for probe in ["startupProbe", "readinessProbe", "livenessProbe"]:
            self.assertEqual(c[probe]["httpGet"], {"path": "/health", "port": "http"})
        svc = d["Service"]["spec"]
        self.assertEqual(svc["type"], "ClusterIP")
        self.assertEqual(svc["selector"], dep["selector"]["matchLabels"])
        self.assertNotIn("externalIPs", svc)
        policy = d["NetworkPolicy"]["spec"]
        self.assertEqual(policy["podSelector"], dep["selector"])
        self.assertEqual(policy["policyTypes"], ["Ingress", "Egress"])
        self.assertEqual(policy["egress"], [])
        self.assertEqual(policy["ingress"][0]["from"], [{"podSelector": {}}])

    def test_bad_schema_and_missing_pin(self):
        invoke("template", "idr", CHART, valid=False)
        for arg in ("backend=invalid", "replicas=0", "replicas=17",
                    "limits.capacity=257", "limits.maxBatch=33",
                    "limits.deadlineMs=0", "limits.deadlineMs=15001",
                    "limits.waitMs=51", "limits.gpuBudgetBytes=23839",
                    "checkpoint.sha256=bad", "checkpoint.configMap=bad/name",
                    "image.pullPolicy=Sometimes", "resources.requests.nvidia\\.com/gpu=2"):
            invoke("template", "idr", CHART, *values(),
                   "--set-string" if arg.startswith("checkpoint.") else "--set",
                   arg, valid=False)

    def test_model_update_changes_pod_template_not_selector(self):
        a, b = render(), render("--set-string", "checkpoint.configMap=model-b",
                               "--set-string", "checkpoint.sha256=" + "b" * 64)
        self.assertEqual(a["Deployment"]["spec"]["selector"],
                         b["Deployment"]["spec"]["selector"])
        self.assertNotEqual(a["Deployment"]["spec"]["template"],
                            b["Deployment"]["spec"]["template"])
        self.assertEqual(a["Service"]["spec"], b["Service"]["spec"])

    def test_custom_batch_deadline(self):
        obj = render("--set", "limits.maxBatch=16", "--set", "limits.waitMs=10",
                     "--set", "limits.deadlineMs=250")
        args = obj["Deployment"]["spec"]["template"]["spec"]["containers"][0]["args"]
        self.assertEqual(dict(zip(args[::2], args[1::2]))["--deadline-ms"], "250")

    def test_lint(self):
        for backend in ("cpu", "cuda"):
            invoke("lint", "--strict", CHART, *values(), "--set", "backend=" + backend)


if __name__ == "__main__":
    unittest.main(verbosity=2)
