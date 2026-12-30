package main

import (
	"context"
	"flag"
	"fmt"
	"log"
	"net"
	"os/signal"
	"syscall"
	"net/http"
	"time"
	"github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/plugin/internal/device"

	"github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/plugin/internal/hub"
)

func main() {
	addr := flag.String("listen", "127.0.0.1:8787", "loopback control and turn API address")
	deviceAddr := flag.String("device-listen", "127.0.0.1:8790", "device proxy listener")
	secret := flag.String("secret-file", "", "device secret file")
	voice := flag.String("voice-command", "", "single local voice adapter")
	flag.Parse()
	host, _, err := net.SplitHostPort(*addr)
	if err != nil || net.ParseIP(host) == nil || !net.ParseIP(host).IsLoopback() {
		log.Fatal("listen address must be a loopback IP and port")
	}
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()
	if *secret != "" || *voice != "" {
		if *secret == "" || *voice == "" { log.Fatal("both device settings required") }
		mux := http.NewServeMux()
		mux.HandleFunc("GET /v1/status", func(w http.ResponseWriter, r *http.Request) {
			w.Header().Set("Content-Type", "application/json")
			fmt.Fprintf(w, `{"device_connected":%t,"mode":"single-voice-adapter"}`, device.Connected())
		})
		mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(204) })
		server := &http.Server{Addr: *addr, Handler: mux, ReadHeaderTimeout: 5*time.Second}
		go func() { if err := server.ListenAndServe(); err != nil && err != http.ErrServerClosed { log.Fatal(err) } }()
		defer server.Close()
		if err := device.Serve(ctx, *deviceAddr, *secret, *voice); err != nil && ctx.Err()==nil { log.Fatal(err) }
		return
	}
	fmt.Printf("connections hub listening on http://%s\n", *addr)
	if err := hub.Serve(ctx, *addr); err != nil {
		log.Fatal(err)
	}
}
