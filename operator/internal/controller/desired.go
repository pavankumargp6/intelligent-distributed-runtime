// Package controller reconciles a bounded, namespace-local CPU/CUDA IDR cluster.
package controller

import (
	"bytes"
	_ "embed"
	"fmt"
	"io"
	"reflect"
	"strings"
	"unicode"

	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
	"k8s.io/apimachinery/pkg/apis/meta/v1/unstructured"
	"k8s.io/apimachinery/pkg/runtime/schema"
	"k8s.io/apimachinery/pkg/util/validation"
	"k8s.io/apimachinery/pkg/util/yaml"
)

const (
	Group             = "runtime.pavankumargp6.github.io"
	Version           = "v1alpha1"
	Kind              = "IDRCluster"
	UIDLabel          = Group + "/cluster-uid"
	ServiceAnnotation = Group + "/coordinator-service-uid"
	fieldManager      = "idr-operator"
)

var (
	Clusters     = schema.GroupVersionResource{Group: Group, Version: Version, Resource: "idrclusters"}
	Services     = schema.GroupVersionResource{Version: "v1", Resource: "services"}
	StatefulSets = schema.GroupVersionResource{Group: "apps", Version: "v1", Resource: "statefulsets"}
	Claims       = schema.GroupVersionResource{Version: "v1", Resource: "persistentvolumeclaims"}
)

// The checked-in asset is generated from the Phase 7A chart (see
// scripts/check_phase7b_chart.sh). No Helm executable, shell, user templates,
// or credentials are needed in the running controller.
//
//go:embed children.yaml
var chart []byte

type configuration struct {
	replicas, gpuReplicas     int64
	image, pullPolicy, secret string
	gpuImage, gpuPullPolicy   string
}

func readSpec(cr *unstructured.Unstructured) (configuration, error) {
	var conf configuration
	if cr.GetName() == "" || len(cr.GetName()) > 44 || len(validation.IsDNS1123Label(cr.GetName())) != 0 || cr.GetUID() == "" || cr.GetNamespace() == "" {
		return conf, fmt.Errorf("invalid cluster identity: require a DNS label of at most 44 characters, namespace and UID")
	}
	var ok bool
	var err error
	conf.replicas, ok, err = unstructured.NestedInt64(cr.Object, "spec", "workerReplicas")
	if err != nil || !ok || conf.replicas < 1 || conf.replicas > 32 {
		return conf, fmt.Errorf("workerReplicas must be an integer in 1..32")
	}
	conf.image, ok, err = unstructured.NestedString(cr.Object, "spec", "image")
	if err != nil || !ok || conf.image == "" || len(conf.image) > 512 || strings.IndexFunc(conf.image, unicode.IsSpace) != -1 {
		return conf, fmt.Errorf("image must be a nonempty image reference without whitespace")
	}
	conf.pullPolicy, ok, err = unstructured.NestedString(cr.Object, "spec", "imagePullPolicy")
	if err != nil || !ok || (conf.pullPolicy != "Always" && conf.pullPolicy != "Never" && conf.pullPolicy != "IfNotPresent") {
		return conf, fmt.Errorf("invalid imagePullPolicy")
	}
	conf.secret, ok, err = unstructured.NestedString(cr.Object, "spec", "existingSecret")
	if err != nil || !ok || len(validation.IsDNS1123Subdomain(conf.secret)) > 0 {
		return conf, fmt.Errorf("existingSecret must be a DNS subdomain")
	}
	conf.gpuReplicas, _, err = unstructured.NestedInt64(cr.Object, "spec", "gpuWorkerReplicas")
	if err != nil || conf.gpuReplicas < 0 || conf.gpuReplicas > 32 {
		return conf, fmt.Errorf("gpuWorkerReplicas must be an integer in 0..32")
	}
	conf.gpuImage, ok, err = unstructured.NestedString(cr.Object, "spec", "gpuImage")
	if !ok {
		conf.gpuImage = "idr-cuda:phase7c"
	}
	if err != nil || conf.gpuImage == "" || len(conf.gpuImage) > 512 || strings.IndexFunc(conf.gpuImage, unicode.IsSpace) != -1 {
		return conf, fmt.Errorf("gpuImage must be a nonempty image reference without whitespace")
	}
	conf.gpuPullPolicy, ok, err = unstructured.NestedString(cr.Object, "spec", "gpuImagePullPolicy")
	if !ok {
		conf.gpuPullPolicy = "IfNotPresent"
	}
	if err != nil || (conf.gpuPullPolicy != "Always" && conf.gpuPullPolicy != "Never" && conf.gpuPullPolicy != "IfNotPresent") {
		return conf, fmt.Errorf("invalid gpuImagePullPolicy")
	}
	return conf, nil
}

type child struct {
	resource schema.GroupVersionResource
	object   *unstructured.Unstructured
}

func desired(cr *unstructured.Unstructured, conf configuration) ([]child, error) {
	// The replacement token appears only in chart-generated names, instance
	// labels and the service DNS reference. The CR name is validated above.
	decoder := yaml.NewYAMLOrJSONDecoder(bytes.NewReader(bytes.ReplaceAll(chart, []byte("idr-template"), []byte(cr.GetName()))), 4096)
	var children []child
	yes := true
	for {
		obj := &unstructured.Unstructured{}
		if err := decoder.Decode(obj); err == io.EOF {
			break
		} else if err != nil {
			return nil, err
		}
		if len(obj.Object) == 0 {
			continue
		}
		obj.SetNamespace(cr.GetNamespace())
		obj.SetOwnerReferences([]metav1.OwnerReference{{
			APIVersion: Group + "/" + Version, Kind: Kind, Name: cr.GetName(), UID: cr.GetUID(), Controller: &yes,
		}})
		labels := obj.GetLabels()
		labels[UIDLabel] = string(cr.GetUID())
		obj.SetLabels(labels)
		switch obj.GetKind() {
		case "Service":
			children = append(children, child{Services, obj})
		case "StatefulSet":
			containers, ok, err := unstructured.NestedSlice(obj.Object, "spec", "template", "spec", "containers")
			if err != nil || !ok || len(containers) != 1 {
				return nil, fmt.Errorf("invalid generated chart container")
			}
			container, ok := containers[0].(map[string]interface{})
			if !ok {
				return nil, fmt.Errorf("invalid generated chart container type")
			}
			container["image"], container["imagePullPolicy"] = conf.image, conf.pullPolicy
			if obj.GetName() == cr.GetName()+"-gpu-workers" {
				container["image"], container["imagePullPolicy"] = conf.gpuImage, conf.gpuPullPolicy
			}
			env, ok, err := unstructured.NestedSlice(container, "env")
			if err != nil || !ok {
				return nil, fmt.Errorf("invalid generated chart environment")
			}
			changed := 0
			for _, e := range env {
				entry := e.(map[string]interface{}) // generated asset, not a user-provided template
				if entry["name"] == "IDR_WORKER_SECRET" || entry["name"] == "IDR_CLIENT_SECRET" {
					if err := unstructured.SetNestedField(entry, conf.secret, "valueFrom", "secretKeyRef", "name"); err != nil {
						return nil, err
					}
					changed++
				}
			}
			if changed != 2 {
				return nil, fmt.Errorf("generated chart is missing credential references")
			}
			if err := unstructured.SetNestedSlice(container, env, "env"); err != nil {
				return nil, err
			}
			if err := unstructured.SetNestedSlice(obj.Object, containers, "spec", "template", "spec", "containers"); err != nil {
				return nil, err
			}
			if obj.GetName() == cr.GetName()+"-workers" {
				if err := unstructured.SetNestedField(obj.Object, conf.replicas, "spec", "replicas"); err != nil {
					return nil, err
				}
			} else if obj.GetName() == cr.GetName()+"-gpu-workers" {
				if err := unstructured.SetNestedField(obj.Object, conf.gpuReplicas, "spec", "replicas"); err != nil {
					return nil, err
				}
			} else if obj.GetName() == cr.GetName()+"-coordinator" {
				// Retain the claim on CR deletion, but bind the retained data
				// logically to this CR UID. A new CR cannot silently reuse it.
				claims, ok, err := unstructured.NestedSlice(obj.Object, "spec", "volumeClaimTemplates")
				if err != nil || !ok || len(claims) != 1 {
					return nil, fmt.Errorf("invalid generated claim template")
				}
				if err := unstructured.SetNestedField(claims[0].(map[string]interface{}), string(cr.GetUID()), "metadata", "labels", UIDLabel); err != nil {
					return nil, err
				}
				if err := unstructured.SetNestedSlice(obj.Object, claims, "spec", "volumeClaimTemplates"); err != nil {
					return nil, err
				}
				if err := unstructured.SetNestedMap(obj.Object, map[string]interface{}{
					"whenDeleted": "Retain", "whenScaled": "Retain",
				}, "spec", "persistentVolumeClaimRetentionPolicy"); err != nil {
					return nil, err
				}
			} else {
				return nil, fmt.Errorf("unexpected generated StatefulSet %s", obj.GetName())
			}
			children = append(children, child{StatefulSets, obj})
		default:
			return nil, fmt.Errorf("unexpected generated kind %s", obj.GetKind())
		}
	}
	if len(children) != 7 {
		return nil, fmt.Errorf("expected four Services and three StatefulSets")
	}
	return children, nil
}

// Compare only declared fields; API defaults (e.g. Service IP, Pod defaults,
// claim metadata) are not desired drift. Declared scalar values including
// explicit false and zero must match, and declared lists must match in length.
func containsDesired(live, want interface{}) bool {
	switch w := want.(type) {
	case map[string]interface{}:
		l, ok := live.(map[string]interface{})
		if !ok {
			return false
		}
		for k, v := range w {
			got, found := l[k]
			if !found || !containsDesired(got, v) {
				return false
			}
		}
		return true
	case []interface{}:
		l, ok := live.([]interface{})
		if !ok || len(l) != len(w) {
			return false
		}
		for i := range w {
			if !containsDesired(l[i], w[i]) {
				return false
			}
		}
		return true
	default:
		return reflect.DeepEqual(live, want)
	}
}
