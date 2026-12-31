package main

import (
	"context"
	"log"
	"os"
	"os/signal"
	"syscall"

	"github.com/pavankumargp6/intelligent-distributed-runtime/operator/internal/controller"
	"k8s.io/client-go/dynamic"
	"k8s.io/client-go/rest"
)

func main() {
	namespace := os.Getenv("POD_NAMESPACE")
	if namespace == "" {
		log.Fatal("POD_NAMESPACE must identify the managed namespace")
	}
	config, err := rest.InClusterConfig()
	if err != nil {
		log.Fatal(err)
	}
	config.QPS = 10
	config.Burst = 20
	client, err := dynamic.NewForConfig(config)
	if err != nil {
		log.Fatal(err)
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if err := controller.Run(ctx, client, namespace); err != nil {
		log.Fatal(err)
	}
}
