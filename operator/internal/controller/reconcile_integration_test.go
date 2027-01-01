//go:build integration

package controller

import (
	"context"
	"io"
	"os"
	"strings"
	"testing"
	"time"

	apierrors "k8s.io/apimachinery/pkg/api/errors"
	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
	"k8s.io/apimachinery/pkg/apis/meta/v1/unstructured"
	"k8s.io/apimachinery/pkg/runtime/schema"
	"k8s.io/apimachinery/pkg/util/yaml"
	"k8s.io/client-go/dynamic"
	"k8s.io/client-go/rest"
	"sigs.k8s.io/controller-runtime/pkg/envtest"
)

func TestReconcileRealAPI(t *testing.T) {
	env := &envtest.Environment{CRDDirectoryPaths: []string{"../../config/crd.yaml"}, ErrorIfCRDPathMissing: true, ControlPlaneStartTimeout: 60 * time.Second}
	// Explicit loopback advertise address supports isolated CI runners with no default network route.
	env.ControlPlane.GetAPIServer().Configure().Set("advertise-address", "127.0.0.1")
	cfg, err := env.Start()
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		if e := env.Stop(); e != nil {
			t.Error(e)
		}
	})
	client, err := dynamic.NewForConfig(cfg)
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Minute)
	defer cancel()
	_, err = client.Resource(schema.GroupVersionResource{Version: "v1", Resource: "namespaces"}).Create(ctx, &unstructured.Unstructured{Object: map[string]interface{}{
		"apiVersion": "v1", "kind": "Namespace", "metadata": map[string]interface{}{"name": "test"},
	}}, metav1.CreateOptions{})
	if err != nil {
		t.Fatal(err)
	}
	r := Reconciler{Client: client, Namespace: "test"}
	crs := client.Resource(Clusters).Namespace("test")
	svc := client.Resource(Services).Namespace("test")
	sts := client.Resource(StatefulSets).Namespace("test")
	pvcs := client.Resource(Claims).Namespace("test")
	create := func(name string, replicas int64) *unstructured.Unstructured {
		t.Helper()
		cr := sample(name)
		cr.SetUID("")
		_ = unstructured.SetNestedField(cr.Object, replicas, "spec", "workerReplicas")
		got, e := crs.Create(ctx, cr, metav1.CreateOptions{})
		if e != nil {
			t.Fatal(e)
		}
		return got
	}
	get := func(api dynamic.ResourceInterface, name string) *unstructured.Unstructured {
		t.Helper()
		o, e := api.Get(ctx, name, metav1.GetOptions{})
		if e != nil {
			t.Fatal(e)
		}
		return o
	}
	reconcile := func(name string) {
		t.Helper()
		active, e := r.Reconcile(ctx, name)
		if e != nil || !active {
			t.Fatalf("reconcile %s active=%t err=%v", name, active, e)
		}
	}
	rejection := func(name string, part string) {
		t.Helper()
		_, e := r.Reconcile(ctx, name)
		if e == nil || !strings.Contains(e.Error(), part) {
			t.Fatalf("expected %q, got %v", part, e)
		}
	}
	update := func(api dynamic.ResourceInterface, o *unstructured.Unstructured, path []string, v interface{}) {
		t.Helper()
		if e := unstructured.SetNestedField(o.Object, v, path...); e != nil {
			t.Fatal(e)
		}
		if _, e := api.Update(ctx, o, metav1.UpdateOptions{}); e != nil {
			t.Fatal(e)
		}
	}
	condition := func(name string) map[string]interface{} {
		t.Helper()
		o := get(crs, name)
		rows, _, _ := unstructured.NestedSlice(o.Object, "status", "conditions")
		if len(rows) != 1 {
			t.Fatal(o.Object)
		}
		return rows[0].(map[string]interface{})
	}

	// CRD must reject invalid count, excess count, invalid name, and mutable
	// credential references on the real API server, not just in Go code.
	for _, bad := range []struct {
		name string
		n    int64
	}{{"too-small", 0}, {"too-large", 33}, {"a.b", 2}, {strings.Repeat("a", 45), 2}} {
		b := sample(bad.name)
		b.SetUID("")
		_ = unstructured.SetNestedField(b.Object, bad.n, "spec", "workerReplicas")
		if _, e := crs.Create(ctx, b, metav1.CreateOptions{}); !apierrors.IsInvalid(e) {
			t.Fatalf("accepted invalid CR %s: %v", bad.name, e)
		}
	}
	// The CRD defaults are applied by the API server when the user only
	// supplies the image. Validate that the controller accepts the result.
	minimal := sample("minimal")
	minimal.SetUID("")
	_ = unstructured.SetNestedMap(minimal.Object, map[string]interface{}{"image": "idr:custom"}, "spec")
	defaulted, err := crs.Create(ctx, minimal, metav1.CreateOptions{})
	if err != nil {
		t.Fatal(err)
	}
	defaultSpec, err := readSpec(defaulted)
	if err != nil || defaultSpec.replicas != 2 || defaultSpec.secret != "idr-auth" || defaultSpec.pullPolicy != "IfNotPresent" {
		t.Fatalf("unexpected server defaults: %+v, %v", defaultSpec, err)
	}
	a := create("alpha", 2)
	b := a.DeepCopy()
	_ = unstructured.SetNestedField(b.Object, "other", "spec", "existingSecret")
	if _, e := crs.Update(ctx, b, metav1.UpdateOptions{}); !apierrors.IsInvalid(e) {
		t.Fatalf("mutable Secret accepted: %v", e)
	}
	reconcile("alpha")
	if condition("alpha")["status"] != "False" {
		t.Fatal("no kubelets should be Ready")
	}
	conf, err := readSpec(a)
	if err != nil {
		t.Fatal(err)
	}
	children, err := desired(a, conf)
	if err != nil {
		t.Fatal(err)
	}
	type state struct {
		api      dynamic.ResourceInterface
		name, rv string
	}
	var snapshot []state
	for _, c := range children {
		api := client.Resource(c.resource).Namespace("test")
		o := get(api, c.object.GetName())
		if !ownedBy(o, a) {
			t.Fatal(o.Object)
		}
		snapshot = append(snapshot, state{api, o.GetName(), o.GetResourceVersion()})
	}
	snapshot = append(snapshot, state{crs, "alpha", get(crs, "alpha").GetResourceVersion()})
	reconcile("alpha")
	for _, s := range snapshot {
		if get(s.api, s.name).GetResourceVersion() != s.rv {
			t.Fatalf("idempotence: %s was changed", s.name)
		}
	}
	t.Log("PASS: actual API creation, ownership, idempotence and no-op status")

	coordService := get(svc, "alpha-coordinator")
	ip, _, _ := unstructured.NestedString(coordService.Object, "spec", "clusterIP")
	if ip == "" || ip == "None" {
		t.Fatal("no server allocated IP")
	}
	update(crs, get(crs, "alpha"), []string{"spec", "workerReplicas"}, int64(3))
	reconcile("alpha")
	w := get(sts, "alpha-workers")
	n, _, _ := unstructured.NestedInt64(w.Object, "spec", "replicas")
	if n != 3 {
		t.Fatal(n)
	}
	update(sts, w, []string{"spec", "replicas"}, int64(1))
	update(sts, get(sts, "alpha-workers"), []string{"spec", "template", "spec", "enableServiceLinks"}, true)
	reconcile("alpha")
	w = get(sts, "alpha-workers")
	n, _, _ = unstructured.NestedInt64(w.Object, "spec", "replicas")
	links, _, _ := unstructured.NestedBool(w.Object, "spec", "template", "spec", "enableServiceLinks")
	if n != 3 || links {
		t.Fatal("desired drift not repaired", n, links)
	}
	currentIP, _, _ := unstructured.NestedString(get(svc, "alpha-coordinator").Object, "spec", "clusterIP")
	if currentIP != ip {
		t.Fatal("service IP lost")
	}
	t.Log("PASS: scale and drift repair via real server-side apply")

	// Envtest has no controller manager. Synthesize only StatefulSet status
	// to verify the controller's condition transition, never as runtime proof.
	for _, row := range []struct {
		name string
		n    int64
	}{{"alpha-coordinator", 1}, {"alpha-workers", 3}, {"alpha-gpu-workers", 0}} {
		o := get(sts, row.name)
		_ = unstructured.SetNestedMap(o.Object, map[string]interface{}{"observedGeneration": o.GetGeneration(), "replicas": row.n, "readyReplicas": row.n, "currentReplicas": row.n, "updatedReplicas": row.n}, "status")
		if _, e := sts.UpdateStatus(ctx, o, metav1.UpdateOptions{}); e != nil {
			t.Fatal(e)
		}
	}
	reconcile("alpha")
	if condition("alpha")["status"] != "True" {
		t.Fatal(condition("alpha"))
	}
	t.Log("PASS: status checks observed generations and replica readiness (synthetic status fixture)")

	// Real admission and reconciliation of NVIDIA extended resources. No
	// device plugin or kubelet: zero ready GPU pods must keep Ready false.
	for _, n := range []int64{-1, 33} {
		bad := get(crs, "alpha")
		_ = unstructured.SetNestedField(bad.Object, n, "spec", "gpuWorkerReplicas")
		if _, e := crs.Update(ctx, bad, metav1.UpdateOptions{}); !apierrors.IsInvalid(e) {
			t.Fatalf("accepted invalid GPU replica count %d: %v", n, e)
		}
	}
	update(crs, get(crs, "alpha"), []string{"spec", "gpuWorkerReplicas"}, int64(1))
	update(crs, get(crs, "alpha"), []string{"spec", "gpuImage"}, "example/cuda:phase7c")
	reconcile("alpha")
	gpu := get(sts, "alpha-gpu-workers")
	gpuCount, _, _ := unstructured.NestedInt64(gpu.Object, "spec", "replicas")
	containers, _, _ := unstructured.NestedSlice(gpu.Object, "spec", "template", "spec", "containers")
	gc := containers[0].(map[string]interface{})
	for _, mode := range []string{"requests", "limits"} {
		quantity, _, _ := unstructured.NestedString(gc, "resources", mode, "nvidia.com/gpu")
		if quantity != "1" {
			t.Fatal(gc)
		}
	}
	crStatus := get(crs, "alpha")
	desiredGPU, _, _ := unstructured.NestedInt64(crStatus.Object, "status", "desiredGPUWorkers")
	readyGPU, _, _ := unstructured.NestedInt64(crStatus.Object, "status", "readyGPUWorkers")
	if gpuCount != 1 || gc["image"] != "example/cuda:phase7c" || desiredGPU != 1 || readyGPU != 0 || condition("alpha")["status"] != "False" {
		t.Fatal(gpu.Object, crStatus.Object)
	}
	update(sts, gpu, []string{"spec", "replicas"}, int64(0))
	reconcile("alpha")
	gpuCount, _, _ = unstructured.NestedInt64(get(sts, "alpha-gpu-workers").Object, "spec", "replicas")
	if gpuCount != 1 {
		t.Fatal("GPU replica drift not repaired")
	}
	// Scale back to zero; object remains owned, no orphan GPU deployment.
	update(crs, get(crs, "alpha"), []string{"spec", "gpuWorkerReplicas"}, int64(0))
	reconcile("alpha")
	gpu = get(sts, "alpha-gpu-workers")
	gpuCount, _, _ = unstructured.NestedInt64(gpu.Object, "spec", "replicas")
	if gpuCount != 0 {
		t.Fatal("GPU scale-down not applied")
	}
	t.Log("PASS: real API GPU replica validation, extended resources, pending readiness, drift repair and scale-to-zero")

	// If Service identity changes, the worker template must roll and resolve
	// the new DNS address. A replaced Service must have a new UID.
	oldUID := coordService.GetUID()
	if e := svc.Delete(ctx, "alpha-coordinator", metav1.DeleteOptions{}); e != nil {
		t.Fatal(e)
	}
	reconcile("alpha")
	replacement := get(svc, "alpha-coordinator")
	if replacement.GetUID() == oldUID {
		t.Fatal("service UID not replaced")
	}
	w = get(sts, "alpha-workers")
	ann, _, _ := unstructured.NestedString(w.Object, "spec", "template", "metadata", "annotations", ServiceAnnotation)
	if ann != string(replacement.GetUID()) {
		t.Fatal("worker rollout marker not changed", ann)
	}
	gpuAnn, _, _ := unstructured.NestedString(get(sts, "alpha-gpu-workers").Object, "spec", "template", "metadata", "annotations", ServiceAnnotation)
	if gpuAnn != string(replacement.GetUID()) {
		t.Fatal("GPU Service marker not changed")
	}
	t.Log("PASS: Service recreation changes both worker rollout markers")

	// Existing durable data for this exact UID is safe to retain after an
	// owned StatefulSet is deleted. A foreign or stale UID is not.
	claim := &unstructured.Unstructured{Object: map[string]interface{}{
		"apiVersion": "v1", "kind": "PersistentVolumeClaim", "metadata": map[string]interface{}{"name": "data-alpha-coordinator-0", "namespace": "test", "labels": map[string]interface{}{UIDLabel: string(a.GetUID())}},
		"spec": map[string]interface{}{"accessModes": []interface{}{"ReadWriteOnce"}, "resources": map[string]interface{}{"requests": map[string]interface{}{"storage": "1Gi"}}},
	}}
	cp, err := pvcs.Create(ctx, claim, metav1.CreateOptions{})
	if err != nil {
		t.Fatal(err)
	}
	if e := sts.Delete(ctx, "alpha-coordinator", metav1.DeleteOptions{}); e != nil {
		t.Fatal(e)
	}
	reconcile("alpha")
	if get(pvcs, cp.GetName()).GetUID() != cp.GetUID() {
		t.Fatal("claim replaced")
	}
	t.Log("PASS: coordinator StatefulSet recreation retains exact claim")

	foreign := &unstructured.Unstructured{Object: map[string]interface{}{"apiVersion": "v1", "kind": "Service", "metadata": map[string]interface{}{"name": "foreign-coordinator", "namespace": "test"}, "spec": map[string]interface{}{"ports": []interface{}{map[string]interface{}{"port": int64(5001)}}}}}
	f, err := svc.Create(ctx, foreign, metav1.CreateOptions{})
	if err != nil {
		t.Fatal(err)
	}
	create("foreign", 2)
	rejection("foreign", "refusing to adopt")
	if get(svc, f.GetName()).GetResourceVersion() != f.GetResourceVersion() {
		t.Fatal("modified foreign Service")
	}
	if _, e := sts.Get(ctx, "foreign-coordinator", metav1.GetOptions{}); !apierrors.IsNotFound(e) {
		t.Fatal("partial creation for foreign cluster", e)
	}
	create("stale", 2)
	claim.SetName("data-stale-coordinator-0")
	if _, e := pvcs.Create(ctx, claim, metav1.CreateOptions{}); e != nil {
		t.Fatal(e)
	}
	rejection("stale", "manual review required")
	if _, e := svc.Get(ctx, "stale-coordinator", metav1.GetOptions{}); !apierrors.IsNotFound(e) {
		t.Fatal("partial creation for stale claim", e)
	}
	if active, e := r.Reconcile(ctx, "absent"); active || e != nil {
		t.Fatalf("absent CR active=%t error=%v", active, e)
	}
	t.Log("PASS: foreign ownership, stale claim and absent CR gates")

	// Run the actual watch/queue with the shipped RBAC, impersonating the
	// controller's service account in a separate namespace. No kubelet or
	// workload execution is claimed by this real-API fixture.
	_, err = client.Resource(schema.GroupVersionResource{Version: "v1", Resource: "namespaces"}).Create(ctx, &unstructured.Unstructured{Object: map[string]interface{}{
		"apiVersion": "v1", "kind": "Namespace", "metadata": map[string]interface{}{"name": "watch"},
	}}, metav1.CreateOptions{})
	if err != nil {
		t.Fatal(err)
	}
	fh, err := os.Open("../../config/controller.yaml")
	if err != nil {
		t.Fatal(err)
	}
	defer fh.Close()
	decoder := yaml.NewYAMLOrJSONDecoder(fh, 4096)
	gvrs := map[string]schema.GroupVersionResource{
		"ServiceAccount": {Version: "v1", Resource: "serviceaccounts"},
		"Role":           {Group: "rbac.authorization.k8s.io", Version: "v1", Resource: "roles"},
		"RoleBinding":    {Group: "rbac.authorization.k8s.io", Version: "v1", Resource: "rolebindings"},
		"Deployment":     {Group: "apps", Version: "v1", Resource: "deployments"},
	}
	for {
		o := &unstructured.Unstructured{}
		if e := decoder.Decode(o); e == io.EOF {
			break
		} else if e != nil {
			t.Fatal(e)
		}
		if len(o.Object) == 0 {
			continue
		}
		gvr, ok := gvrs[o.GetKind()]
		if !ok {
			t.Fatal(o.GetKind())
		}
		o.SetNamespace("watch")
		if _, e := client.Resource(gvr).Namespace("watch").Create(ctx, o, metav1.CreateOptions{}); e != nil {
			t.Fatal(e)
		}
	}
	saConfig := rest.CopyConfig(cfg)
	saConfig.Impersonate = rest.ImpersonationConfig{UserName: "system:serviceaccount:watch:idr-operator", Groups: []string{"system:serviceaccounts", "system:serviceaccounts:watch", "system:authenticated"}}
	sa, err := dynamic.NewForConfig(saConfig)
	if err != nil {
		t.Fatal(err)
	}
	_, err = sa.Resource(schema.GroupVersionResource{Version: "v1", Resource: "secrets"}).Namespace("watch").Get(ctx, "idr-auth", metav1.GetOptions{})
	if !apierrors.IsForbidden(err) {
		t.Fatalf("service account should not read Secrets: %v", err)
	}
	_, err = sa.Resource(StatefulSets).Namespace("test").Get(ctx, "alpha-workers", metav1.GetOptions{})
	if !apierrors.IsForbidden(err) {
		t.Fatalf("service account should not access other namespace: %v", err)
	}
	watchCtx, stop := context.WithCancel(ctx)
	done := make(chan error, 1)
	go func() { done <- Run(watchCtx, sa, "watch") }()
	defer func() {
		stop()
		select {
		case e := <-done:
			if e != nil && e != context.Canceled {
				t.Error(e)
			}
		case <-time.After(10 * time.Second):
			t.Error("watch loop did not stop")
		}
	}()
	watchCRs := client.Resource(Clusters).Namespace("watch")
	watchSTS := client.Resource(StatefulSets).Namespace("watch")
	watchSvc := client.Resource(Services).Namespace("watch")
	eventually := func(f func() bool, label string) {
		t.Helper()
		deadline := time.Now().Add(35 * time.Second)
		for time.Now().Before(deadline) {
			if f() {
				return
			}
			time.Sleep(200 * time.Millisecond)
		}
		t.Fatalf("timed out: %s", label)
	}
	watched := sample("watched")
	watched.SetNamespace("watch")
	watched.SetUID("")
	if _, e := watchCRs.Create(ctx, watched, metav1.CreateOptions{}); e != nil {
		t.Fatal(e)
	}
	eventually(func() bool { _, e := watchSTS.Get(ctx, "watched-workers", metav1.GetOptions{}); return e == nil }, "watch-driven creation")
	update(watchCRs, get(watchCRs, "watched"), []string{"spec", "workerReplicas"}, int64(2))
	eventually(func() bool {
		o, e := watchSTS.Get(ctx, "watched-workers", metav1.GetOptions{})
		if e != nil {
			return false
		}
		n, _, _ := unstructured.NestedInt64(o.Object, "spec", "replicas")
		return n == 2
	}, "watch-driven scale")
	oldServiceUID := get(watchSvc, "watched-coordinator").GetUID()
	if e := watchSvc.Delete(ctx, "watched-coordinator", metav1.DeleteOptions{}); e != nil {
		t.Fatal(e)
	}
	eventually(func() bool {
		o, e := watchSvc.Get(ctx, "watched-coordinator", metav1.GetOptions{})
		if e != nil || o.GetUID() == oldServiceUID {
			return false
		}
		w, e := watchSTS.Get(ctx, "watched-workers", metav1.GetOptions{})
		if e != nil {
			return false
		}
		uid, _, _ := unstructured.NestedString(w.Object, "spec", "template", "metadata", "annotations", ServiceAnnotation)
		return uid == string(o.GetUID())
	}, "periodic repair after service loss")
	t.Log("PASS: actual namespace-scoped RBAC, informer/queue creation and scale, periodic self-healing")
}
