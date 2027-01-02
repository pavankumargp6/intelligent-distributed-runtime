"""Verify fixed metric contract, HPA bounds and actual Helm rendering."""
import json
import re
import sys
import unittest

from test_phase7f_chart import CHART, ROOT, invoke, render, values

sys.path.insert(0, str(ROOT / "inference"))
from metrics import COUNTERS, GAUGES, HISTOGRAMS, PREFIX


class ObservabilityTests(unittest.TestCase):
    def test_default_fixed_replicas(self):
        d = render()
        self.assertNotIn("HorizontalPodAutoscaler", d)
        self.assertEqual(d["Deployment"]["spec"]["replicas"], 1)
        self.assertNotIn("prometheus.io/scrape", d["Deployment"]["spec"]["template"]["metadata"]["annotations"])

    def test_cpu_hpa(self):
        d = render("--set", "autoscaling.enabled=true,autoscaling.minReplicas=2,autoscaling.maxReplicas=5,metrics.scrapeAnnotations=true")
        spec = d["HorizontalPodAutoscaler"]["spec"]
        self.assertNotIn("replicas", d["Deployment"]["spec"])
        self.assertEqual(spec["scaleTargetRef"]["name"], d["Deployment"]["metadata"]["name"])
        self.assertEqual((spec["minReplicas"], spec["maxReplicas"]), (2, 5))
        self.assertEqual(spec["metrics"][0]["resource"]["target"]["averageUtilization"], 65)
        self.assertEqual(spec["behavior"]["scaleDown"]["stabilizationWindowSeconds"], 300)
        self.assertEqual(d["Deployment"]["spec"]["template"]["metadata"]["annotations"]["prometheus.io/path"], "/metrics")

    def test_queue_hpa(self):
        d = render("--set", "autoscaling.enabled=true,autoscaling.metric=queue,autoscaling.queueAverage=12")
        spec = d["HorizontalPodAutoscaler"]["spec"]
        self.assertEqual(spec["metrics"], [{"type": "Pods", "pods": {"metric": {"name": "idr_inference_pending_requests"}, "target": {"type": "AverageValue", "averageValue": "12"}}}])

    def test_reject_unsafe_config(self):
        for val in ("backend=cuda,autoscaling.enabled=true", "autoscaling.enabled=true,autoscaling.minReplicas=5,autoscaling.maxReplicas=4",
                    "autoscaling.maxReplicas=17", "autoscaling.cpuUtilization=0", "autoscaling.queueAverage=257",
                    "autoscaling.metric=other", "metrics.scrapeAnnotations=1"):
            invoke("template", "idr", CHART, *values(), "--set", val, valid=False)

    def test_dashboard_and_scrape_contract(self):
        folder = ROOT / "packaging/observability"
        dashboard = json.loads((folder / "idr-inference-dashboard.json").read_text())
        names = {PREFIX + name for name, _ in list(COUNTERS.values()) + list(GAUGES.values())}
        names.add(PREFIX + "batches_by_size_total")
        names.update(PREFIX + name + "_bucket" for name, _ in HISTOGRAMS.values())
        for panel in dashboard["panels"]:
            for target in panel["targets"]:
                self.assertTrue(set(re.findall(r"\bidr_inference_\w+", target["expr"])) <= names)
        self.assertIn("sum by (le)", json.dumps(dashboard))
        self.assertIn("role: pod", (folder / "prometheus-scrape.example.yaml").read_text())
        self.assertIn("idr_inference_pending_requests", (folder / "prometheus-adapter-rule.example.yaml").read_text())


if __name__ == "__main__":
    unittest.main(verbosity=2)
