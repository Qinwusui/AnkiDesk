// Command ankidesk-edge terminates HTTPS and forwards HTTP/WebSockets through
// a fixed loopback listener. It never has database or TURN control credentials.
package main

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"net"
	"net/http"
	"net/http/httputil"
	"net/url"
	"os"
	"os/signal"
	"syscall"
	"time"
)

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func handler(target *url.URL) http.Handler {
	return &httputil.ReverseProxy{Rewrite: func(r *httputil.ProxyRequest) {
		r.SetURL(target)
		r.SetXForwarded()
		host, _, err := net.SplitHostPort(r.In.RemoteAddr)
		if err == nil {
			r.Out.Header.Set("X-Real-IP", host)
		} else {
			r.Out.Header.Del("X-Real-IP")
		}
	}, ErrorHandler: func(w http.ResponseWriter, _ *http.Request, _ error) {
		http.Error(w, "backend unavailable", http.StatusBadGateway)
	}}
}

func run() error {
	target, err := apiOrigin(os.Getenv("ANKIDESK_EDGE_UPSTREAM"))
	if err != nil {
		return err
	}
	cert, key := os.Getenv("ANKIDESK_EDGE_CERT"), os.Getenv("ANKIDESK_EDGE_KEY")
	if _, err := tls.LoadX509KeyPair(cert, key); err != nil {
		return errors.New("edge certificate/key unavailable")
	}
	srv := &http.Server{Addr: os.Getenv("ANKIDESK_EDGE_ADDR"), Handler: handler(target),
		ReadHeaderTimeout: 10 * time.Second, IdleTimeout: 90 * time.Second, MaxHeaderBytes: 16384,
		TLSConfig: &tls.Config{MinVersion: tls.VersionTLS12, GetCertificate: func(*tls.ClientHelloInfo) (*tls.Certificate, error) {
			// Read current renewal symlinks for each handshake, without a root reload hook.
			pair, err := tls.LoadX509KeyPair(cert, key)
			return &pair, err
		}}}
	if srv.Addr == "" {
		srv.Addr = ":8443"
	}
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
	defer stop()
	done := make(chan error, 1)
	if os.Getenv("ANKIDESK_EDGE_TURN") == "1" {
		ln, err := net.Listen("tcp", srv.Addr)
		if err != nil {
			return err
		}
		go func() { done <- serveShared(srv, ln, turnUpstream) }()
	} else {
		go func() { done <- srv.ListenAndServeTLS("", "") }()
	}
	select {
	case err := <-done:
		return err
	case <-ctx.Done():
	}
	shutdown, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	return srv.Shutdown(shutdown)
}

func apiOrigin(raw string) (*url.URL, error) {
	// API and session-control are different trust domains despite both being
	// loopback listeners. Never make the private control origin configurable here.
	if raw != "http://127.0.0.1:18080" {
		return nil, errors.New("edge upstream must be the designated API origin http://127.0.0.1:18080")
	}
	return url.Parse(raw)
}
