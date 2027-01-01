package controller

import (
	"strings"
	"testing"

	"k8s.io/apimachinery/pkg/apis/meta/v1/unstructured"
	"k8s.io/apimachinery/pkg/types"
)

func sample(name string) *unstructured.Unstructured {
	cr := &unstructured.Unstructured{Object: map[string]interface{}{
		"apiVersion": Group + "/" + Version, "kind": Kind,
		"metadata": map[string]interface{}{"name": name, "namespace": "test"},
		"spec":     map[string]interface{}{"image": "idr:custom", "imagePullPolicy": "Never", "workerReplicas": int64(3), "existingSecret": "custom-auth"},
	}}
	cr.SetUID(types.UID("example-uid"))
	return cr
}

func TestReadSpec(t *testing.T) {
	for _, tc := range []struct {
		name   string
		change func(*unstructured.Unstructured)
		valid  bool
	}{
		{"valid", func(*unstructured.Unstructured) {}, true},
		{"zero", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, int64(0), "spec", "workerReplicas")
		}, false},
		{"max", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, int64(32), "spec", "workerReplicas")
		}, true},
		{"above max", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, int64(33), "spec", "workerReplicas")
		}, false},
		{"bad type", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, "2", "spec", "workerReplicas")
		}, false},
		{"bad image", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, "bad image", "spec", "image")
		}, false},
		{"bad policy", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, "sometimes", "spec", "imagePullPolicy")
		}, false},
		{"bad secret", func(c *unstructured.Unstructured) {
			_ = unstructured.SetNestedField(c.Object, "", "spec", "existingSecret")
		}, false},
		{"long name", func(c *unstructured.Unstructured) { c.SetName(strings.Repeat("a", 45)) }, false},
		{"dotted name", func(c *unstructured.Unstructured) { c.SetName("a.b") }, false},
		{"no UID", func(c *unstructured.Unstructured) { c.SetUID("") }, false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			cr := sample("sample")
			tc.change(cr)
			_, e := readSpec(cr)
			if (e == nil) != tc.valid {
				t.Fatalf("valid=%t err=%v", tc.valid, e)
			}
		})
	}
}

func TestDesiredUsesChartAndSafeIdentity(t *testing.T) {
	cr := sample("example")
	conf, err := readSpec(cr)
	if err != nil {
		t.Fatal(err)
	}
	children, err := desired(cr, conf)
	if err != nil {
		t.Fatal(err)
	}
	if len(children) != 7 {
		t.Fatal(len(children))
	}
	seen := map[string]int{}
	for _, c := range children {
		o := c.object
		seen[o.GetName()]++
		if o.GetNamespace() != "test" || !ownedBy(o, cr) || o.GetLabels()[UIDLabel] != "example-uid" {
			t.Fatal(o.Object)
		}
		if c.resource != StatefulSets {
			continue
		}
		pod, _, _ := unstructured.NestedMap(o.Object, "spec", "template", "spec")
		if pod["enableServiceLinks"] != false || pod["automountServiceAccountToken"] != false {
			t.Fatal(pod)
		}
		containers := pod["containers"].([]interface{})
		container := containers[0].(map[string]interface{})
		wantImage, wantPolicy := "idr:custom", "Never"
		if o.GetName() == "example-gpu-workers" {
			wantImage, wantPolicy = "idr-cuda:phase7c", "IfNotPresent"
		}
		if container["image"] != wantImage || container["imagePullPolicy"] != wantPolicy {
			t.Fatal(container)
		}
		credentials := 0
		for _, e := range container["env"].([]interface{}) {
			entry := e.(map[string]interface{})
			if entry["name"] == "IDR_WORKER_SECRET" || entry["name"] == "IDR_CLIENT_SECRET" {
				name, _, _ := unstructured.NestedString(entry, "valueFrom", "secretKeyRef", "name")
				if name != "custom-auth" {
					t.Fatal(entry)
				}
				credentials++
			}
			if entry["name"] == "IDR_COORDINATOR_SERVICE" && entry["value"] != "example-coordinator" {
				t.Fatal(entry)
			}
		}
		if credentials != 2 {
			t.Fatal(credentials)
		}
		replicas, _, _ := unstructured.NestedInt64(o.Object, "spec", "replicas")
		if o.GetName() == "example-coordinator" {
			if replicas != 1 {
				t.Fatal(replicas)
			}
			retention, _, _ := unstructured.NestedString(o.Object, "spec", "persistentVolumeClaimRetentionPolicy", "whenDeleted")
			if retention != "Retain" {
				t.Fatal("claim retention is not explicit")
			}
			claims, _, _ := unstructured.NestedSlice(o.Object, "spec", "volumeClaimTemplates")
			claim := claims[0].(map[string]interface{})
			uid, _, _ := unstructured.NestedString(claim, "metadata", "labels", UIDLabel)
			if uid != "example-uid" {
				t.Fatal(claim)
			}
			if _, ok := claim["metadata"].(map[string]interface{})["ownerReferences"]; ok {
				t.Fatal("PVC must not be owned by CR")
			}
		} else if o.GetName() == "example-gpu-workers" {
			if replicas != 0 {
				t.Fatal(replicas)
			}
		} else if replicas != 3 {
			t.Fatal(replicas)
		}
	}
	if len(seen) != 4 || seen["example-gpu-workers"] != 2 || seen["example-coordinator"] != 2 || seen["example-workers"] != 2 || seen["example-coordinator-peer"] != 1 {
		t.Fatal(seen)
	}
}

func TestContainsDesiredDefaultsAndFalse(t *testing.T) {
	want := map[string]interface{}{"spec": map[string]interface{}{"enabled": false, "count": int64(0), "ports": []interface{}{map[string]interface{}{"port": int64(5001)}}}}
	live := map[string]interface{}{"spec": map[string]interface{}{"enabled": false, "count": int64(0), "ports": []interface{}{map[string]interface{}{"port": int64(5001), "protocol": "TCP"}}, "defaulted": "value"}}
	if !containsDesired(live, want) {
		t.Fatal("API defaults should not force updates")
	}
	live["spec"].(map[string]interface{})["enabled"] = true
	if containsDesired(live, want) {
		t.Fatal("explicit false was ignored")
	}
	live["spec"].(map[string]interface{})["enabled"] = false
	live["spec"].(map[string]interface{})["count"] = int64(1)
	if containsDesired(live, want) {
		t.Fatal("explicit zero was ignored")
	}
}

func TestReplicaStatusRejectsStaleRollout(t *testing.T) {
	o := &unstructured.Unstructured{Object: map[string]interface{}{"metadata": map[string]interface{}{"generation": int64(2)}, "status": map[string]interface{}{"observedGeneration": int64(1), "readyReplicas": int64(2), "currentReplicas": int64(2), "updatedReplicas": int64(2)}}}
	if _, ok := replicaStatus(o, 2); ok {
		t.Fatal("accepted stale generation")
	}
	_ = unstructured.SetNestedField(o.Object, int64(2), "status", "observedGeneration")
	_ = unstructured.SetNestedField(o.Object, int64(1), "status", "updatedReplicas")
	if _, ok := replicaStatus(o, 2); ok {
		t.Fatal("accepted incomplete rollout")
	}
	_ = unstructured.SetNestedField(o.Object, int64(2), "status", "updatedReplicas")
	if _, ok := replicaStatus(o, 2); !ok {
		t.Fatal("rejected fully observed rollout")
	}
}

func TestGPUConfiguration(t *testing.T) {
	for _, bad := range []interface{}{int64(-1), int64(33), "1", float64(1.5)} {
		cr := sample("sample")
		_ = unstructured.SetNestedField(cr.Object, bad, "spec", "gpuWorkerReplicas")
		if _, err := readSpec(cr); err == nil {
			t.Fatalf("accepted invalid GPU replica count %v", bad)
		}
	}
	cr := sample("sample")
	_ = unstructured.SetNestedField(cr.Object, int64(32), "spec", "gpuWorkerReplicas")
	_ = unstructured.SetNestedField(cr.Object, "gpu:tag", "spec", "gpuImage")
	_ = unstructured.SetNestedField(cr.Object, "Never", "spec", "gpuImagePullPolicy")
	conf, err := readSpec(cr)
	if err != nil || conf.gpuReplicas != 32 || conf.gpuImage != "gpu:tag" || conf.gpuPullPolicy != "Never" {
		t.Fatal(conf, err)
	}
	children, err := desired(cr, conf)
	if err != nil {
		t.Fatal(err)
	}
	for _, c := range children {
		if c.resource != StatefulSets || c.object.GetName() != "sample-gpu-workers" {
			continue
		}
		count, _, _ := unstructured.NestedInt64(c.object.Object, "spec", "replicas")
		if count != 32 {
			t.Fatal(count)
		}
		containers, _, _ := unstructured.NestedSlice(c.object.Object, "spec", "template", "spec", "containers")
		gc := containers[0].(map[string]interface{})
		if gc["image"] != "gpu:tag" || gc["imagePullPolicy"] != "Never" {
			t.Fatal(gc)
		}
		return
	}
	t.Fatal("GPU worker template missing")
}
