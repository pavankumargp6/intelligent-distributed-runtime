package controller

import (
	"context"
	"encoding/json"
	"fmt"
	"reflect"
	"time"

	apierrors "k8s.io/apimachinery/pkg/api/errors"
	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
	"k8s.io/apimachinery/pkg/apis/meta/v1/unstructured"
	"k8s.io/apimachinery/pkg/types"
	"k8s.io/client-go/dynamic"
)

type Reconciler struct {
	Client    dynamic.Interface
	Namespace string
}

func ownedBy(obj, cr *unstructured.Unstructured) bool {
	ref := metav1.GetControllerOf(obj)
	return ref != nil && ref.UID == cr.GetUID() && ref.Name == cr.GetName() && ref.Kind == Kind && ref.APIVersion == Group+"/"+Version
}

func (r *Reconciler) get(ctx context.Context, c child) (*unstructured.Unstructured, error) {
	obj, err := r.Client.Resource(c.resource).Namespace(r.Namespace).Get(ctx, c.object.GetName(), metav1.GetOptions{})
	if apierrors.IsNotFound(err) {
		return nil, nil
	}
	return obj, err
}

func (r *Reconciler) preflight(ctx context.Context, cr *unstructured.Unstructured, children []child) error {
	// Refuse to take over Helm releases, foreign CR children, or a retained
	// PVC belonging to a previous CR with the same name.
	pvc, err := r.Client.Resource(Claims).Namespace(r.Namespace).Get(ctx, "data-"+cr.GetName()+"-coordinator-0", metav1.GetOptions{})
	if err != nil && !apierrors.IsNotFound(err) {
		return err
	}
	if err == nil && (pvc.GetLabels()[UIDLabel] != string(cr.GetUID()) || pvc.GetDeletionTimestamp() != nil) {
		return fmt.Errorf("retained or deleting PVC %s does not belong to this live cluster; manual review required", pvc.GetName())
	}
	for _, c := range children {
		live, err := r.get(ctx, c)
		if err != nil {
			return err
		}
		if live != nil && (!ownedBy(live, cr) || live.GetDeletionTimestamp() != nil) {
			return fmt.Errorf("refusing to adopt or modify foreign/deleting %s %s", live.GetKind(), live.GetName())
		}
	}
	return nil
}

func (r *Reconciler) ensure(ctx context.Context, cr *unstructured.Unstructured, c child) (*unstructured.Unstructured, error) {
	api := r.Client.Resource(c.resource).Namespace(r.Namespace)
	live, err := r.get(ctx, c)
	if err != nil {
		return nil, err
	}
	if live == nil {
		// Create, not upsert: a racing foreign creator cannot be adopted.
		return api.Create(ctx, c.object, metav1.CreateOptions{FieldManager: fieldManager})
	}
	if !ownedBy(live, cr) || live.GetDeletionTimestamp() != nil {
		return nil, fmt.Errorf("ownership changed for %s", c.object.GetName())
	}
	if containsDesired(live.Object["spec"], c.object.Object["spec"]) &&
		containsDesired(stringMap(live.GetLabels()), stringMap(c.object.GetLabels())) {
		return live, nil
	}
	// Server-side apply repairs declared drift without replacing API-assigned
	// ClusterIPs, status, or other defaulted fields. Only our own children
	// may be patched, and resourceVersion + UID protect the GET/patch race.
	patch := c.object.DeepCopy()
	patch.SetResourceVersion(live.GetResourceVersion())
	patch.SetUID(live.GetUID())
	data, err := json.Marshal(patch.Object)
	if err != nil {
		return nil, err
	}
	force := true
	applied, err := api.Patch(ctx, patch.GetName(), types.ApplyPatchType, data, metav1.PatchOptions{
		FieldManager: fieldManager, Force: &force,
	})
	if err != nil {
		return nil, err
	}
	if !containsDesired(applied.Object["spec"], c.object.Object["spec"]) ||
		!containsDesired(stringMap(applied.GetLabels()), stringMap(c.object.GetLabels())) {
		return nil, fmt.Errorf("declared fields did not converge for %s", c.object.GetName())
	}
	return applied, nil
}

func stringMap(in map[string]string) map[string]interface{} {
	out := make(map[string]interface{}, len(in))
	for k, v := range in {
		out[k] = v
	}
	return out
}

func replicaStatus(obj *unstructured.Unstructured, desired int64) (int64, bool) {
	ready, _, _ := unstructured.NestedInt64(obj.Object, "status", "readyReplicas")
	current, _, _ := unstructured.NestedInt64(obj.Object, "status", "currentReplicas")
	updated, _, _ := unstructured.NestedInt64(obj.Object, "status", "updatedReplicas")
	observed, _, _ := unstructured.NestedInt64(obj.Object, "status", "observedGeneration")
	return ready, observed == obj.GetGeneration() && observed > 0 && ready == desired && current == desired && updated == desired
}

func (r *Reconciler) status(ctx context.Context, cr *unstructured.Unstructured, desired, workers, desiredGPU, gpuWorkers int64, coordinator, ready bool, reason, message string) error {
	old, _, _ := unstructured.NestedMap(cr.Object, "status")
	status := "False"
	if ready {
		status = "True"
	}
	transition := time.Now().UTC().Format(time.RFC3339)
	prior, _, _ := unstructured.NestedSlice(cr.Object, "status", "conditions")
	for _, item := range prior {
		c, ok := item.(map[string]interface{})
		if ok && c["type"] == "KubernetesReady" && c["status"] == status {
			if s, ok := c["lastTransitionTime"].(string); ok {
				transition = s
			}
		}
	}
	next := map[string]interface{}{
		"observedGeneration": cr.GetGeneration(), "desiredWorkers": desired, "readyWorkers": workers, "coordinatorReady": coordinator,
		"desiredGPUWorkers": desiredGPU, "readyGPUWorkers": gpuWorkers,
		"conditions": []interface{}{map[string]interface{}{
			"type": "KubernetesReady", "status": status, "reason": reason, "message": message,
			"observedGeneration": cr.GetGeneration(), "lastTransitionTime": transition,
		}},
	}
	if reflect.DeepEqual(old, next) {
		return nil
	}
	cp := cr.DeepCopy()
	if err := unstructured.SetNestedMap(cp.Object, next, "status"); err != nil {
		return err
	}
	_, err := r.Client.Resource(Clusters).Namespace(r.Namespace).UpdateStatus(ctx, cp, metav1.UpdateOptions{FieldManager: fieldManager})
	return err
}

// Reconcile returns active=false for a deleted or deleting CR, so the queue
// forgets it. All other errors are retried with bounded backoff by the runner.
func (r *Reconciler) Reconcile(ctx context.Context, name string) (active bool, err error) {
	cr, err := r.Client.Resource(Clusters).Namespace(r.Namespace).Get(ctx, name, metav1.GetOptions{})
	if apierrors.IsNotFound(err) {
		return false, nil
	}
	if err != nil {
		return true, err
	}
	if cr.GetDeletionTimestamp() != nil {
		return false, nil
	}
	conf, err := readSpec(cr)
	if err != nil {
		_ = r.status(ctx, cr, 0, 0, 0, 0, false, false, "InvalidSpec", err.Error())
		return true, err
	}
	children, err := desired(cr, conf)
	if err != nil {
		return true, err
	}
	if err = r.preflight(ctx, cr, children); err != nil {
		_ = r.status(ctx, cr, conf.replicas, 0, conf.gpuReplicas, 0, false, false, "ReconcileError", err.Error())
		return true, err
	}
	fail := func(e error) (bool, error) {
		_ = r.status(ctx, cr, conf.replicas, 0, conf.gpuReplicas, 0, false, false, "ReconcileError", e.Error())
		return true, e
	}
	// Always reconcile Services first. Binding a worker pod template to the
	// Service UID triggers a rollout when DNS needs resolving again.
	var serviceUID string
	for _, c := range children {
		if c.resource != Services {
			continue
		}
		live, e := r.ensure(ctx, cr, c)
		if e != nil {
			return fail(e)
		}
		if c.object.GetName() == name+"-coordinator" {
			serviceUID = string(live.GetUID())
		}
	}
	if serviceUID == "" {
		return fail(fmt.Errorf("coordinator Service UID unavailable"))
	}
	var workers, gpuWorkers int64
	var coordinatorReady, workersReady, gpuReady bool
	for _, c := range children {
		if c.resource != StatefulSets {
			continue
		}
		isWorker := c.object.GetName() == name+"-workers"
		isGPU := c.object.GetName() == name+"-gpu-workers"
		if isWorker || isGPU {
			if e := unstructured.SetNestedField(c.object.Object, serviceUID, "spec", "template", "metadata", "annotations", ServiceAnnotation); e != nil {
				return fail(e)
			}
		}
		live, e := r.ensure(ctx, cr, c)
		if e != nil {
			return fail(e)
		}
		if isWorker {
			workers, workersReady = replicaStatus(live, conf.replicas)
		} else if isGPU {
			gpuWorkers, gpuReady = replicaStatus(live, conf.gpuReplicas)
		} else {
			_, coordinatorReady = replicaStatus(live, 1)
		}
	}
	ready := coordinatorReady && workersReady && gpuReady
	reason, message := "Reconciling", "Waiting for StatefulSet generations and replicas"
	if ready {
		reason, message = "ReplicasReady", "Kubernetes replicas ready; runtime worker registration is not checked"
	}
	return true, r.status(ctx, cr, conf.replicas, workers, conf.gpuReplicas, gpuWorkers, coordinatorReady, ready, reason, message)
}
