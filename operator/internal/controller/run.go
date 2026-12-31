package controller

import (
	"context"
	"k8s.io/apimachinery/pkg/apis/meta/v1/unstructured"
	"k8s.io/client-go/dynamic"
	"k8s.io/client-go/dynamic/dynamicinformer"
	"k8s.io/client-go/tools/cache"
	"k8s.io/client-go/util/workqueue"
	"log"
	"time"
)

// Run watches custom resources in one namespace and periodically reconciles
// their children. It returns when its context is cancelled.
func Run(ctx context.Context, client dynamic.Interface, namespace string) error {
	r := Reconciler{Client: client, Namespace: namespace}
	q := workqueue.NewTypedRateLimitingQueue(workqueue.DefaultTypedControllerRateLimiter[string]())
	defer q.ShutDown()
	factory := dynamicinformer.NewFilteredDynamicSharedInformerFactory(client, 0, namespace, nil)
	informer := factory.ForResource(Clusters).Informer()
	enqueue := func(obj interface{}) {
		if cr, ok := obj.(*unstructured.Unstructured); ok {
			q.Add(cr.GetName())
		}
	}
	_, err := informer.AddEventHandler(cache.ResourceEventHandlerFuncs{
		AddFunc: enqueue,
		UpdateFunc: func(old, new interface{}) {
			a, aok := old.(*unstructured.Unstructured)
			b, bok := new.(*unstructured.Unstructured)
			if aok && bok && (a.GetGeneration() != b.GetGeneration() || a.GetUID() != b.GetUID() || b.GetDeletionTimestamp() != nil) {
				enqueue(new)
			}
		},
		DeleteFunc: func(obj interface{}) {
			if tombstone, ok := obj.(cache.DeletedFinalStateUnknown); ok {
				obj = tombstone.Obj
			}
			enqueue(obj)
		},
	})
	if err != nil {
		return err
	}
	factory.Start(ctx.Done())
	if !cache.WaitForCacheSync(ctx.Done(), informer.HasSynced) {
		return ctx.Err()
	}
	go func() { <-ctx.Done(); q.ShutDown() }()
	log.Printf("watching IDRCluster in namespace %q", namespace)
	for {
		key, quit := q.Get()
		if quit {
			return nil
		}
		func() {
			defer q.Done(key)
			request, cancel := context.WithTimeout(ctx, 30*time.Second)
			defer cancel()
			active, err := r.Reconcile(request, key)
			if err != nil {
				log.Printf("cluster %q: %v", key, err)
				q.AddRateLimited(key)
				return
			}
			q.Forget(key)
			// Child state and PVC ownership are checked even without a CR
			// event. A periodic requeue needs no child list/watch permission.
			if active {
				q.AddAfter(key, 5*time.Second)
			}
		}()
	}
}
