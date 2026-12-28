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
	"path/filepath"
	"strings"
	"syscall"
	"time"
)

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func openDownloads(dir string) (*os.Root, error) {
	if dir == "" {
		return nil, nil
	}
	if !filepath.IsAbs(dir) {
		return nil, errors.New("edge downloads directory must be an absolute path")
	}
	info, err := os.Stat(dir)
	if err != nil {
		return nil, fmt.Errorf("edge downloads directory unavailable: %w", err)
	}
	if !info.IsDir() {
		return nil, errors.New("edge downloads path is not a directory")
	}
	return os.OpenRoot(dir)
}

func handler(target *url.URL) http.Handler {
	return handlerWithDownloads(target, nil)
}

func handlerWithDownloads(target *url.URL, downloads *os.Root) http.Handler {
	proxy := &httputil.ReverseProxy{Rewrite: func(r *httputil.ProxyRequest) {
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
	if downloads == nil {
		return proxy
	}
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/downloads" || strings.HasPrefix(r.URL.Path, "/downloads/") {
			serveDownload(downloads, w, r)
			return
		}
		proxy.ServeHTTP(w, r)
	})
}

func serveDownload(root *os.Root, w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet && r.Method != http.MethodHead {
		w.Header().Set("Allow", "GET, HEAD")
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	if r.URL.Path == "/downloads" {
		http.Redirect(w, r, "/downloads/", http.StatusMovedPermanently)
		return
	}
	name := strings.TrimPrefix(r.URL.Path, "/downloads/")
	if name == "" {
		name = "index.html"
	}
	if name == "." || name == ".." || strings.HasPrefix(name, ".") || strings.ContainsAny(name, "/\\\x00") {
		http.NotFound(w, r)
		return
	}
	f, err := root.Open(name)
	if err != nil {
		http.NotFound(w, r)
		return
	}
	defer f.Close()
	fi, err := f.Stat()
	if err != nil || !fi.Mode().IsRegular() {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Header().Set("Cache-Control", "public, max-age=300")
	ext := strings.ToLower(filepath.Ext(name))
	switch {
	case ext == ".html":
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; img-src 'self' data:; base-uri 'none'; frame-ancestors 'none'")
	case name == "SHA256SUMS" || ext == ".txt":
		w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	case ext == ".dmg":
		w.Header().Set("Content-Type", "application/x-apple-diskimage")
		w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, name))
	case ext == ".exe":
		w.Header().Set("Content-Type", "application/vnd.microsoft.portable-executable")
		w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, name))
	case ext == ".apk":
		w.Header().Set("Content-Type", "application/vnd.android.package-archive")
		w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, name))
	case ext == ".zip":
		w.Header().Set("Content-Type", "application/zip")
		w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, name))
	default:
		w.Header().Set("Content-Type", "application/octet-stream")
		w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, name))
	}
	http.ServeContent(w, r, name, fi.ModTime(), f)
}

func run() error {
	target, err := apiOrigin(os.Getenv("ANKIDESK_EDGE_UPSTREAM"))
	if err != nil {
		return err
	}
	downloads, err := openDownloads(os.Getenv("ANKIDESK_EDGE_DOWNLOADS_DIR"))
	if err != nil {
		return err
	}
	if downloads != nil {
		defer downloads.Close()
	}
	cert, key := os.Getenv("ANKIDESK_EDGE_CERT"), os.Getenv("ANKIDESK_EDGE_KEY")
	if _, err := tls.LoadX509KeyPair(cert, key); err != nil {
		return errors.New("edge certificate/key unavailable")
	}
	srv := &http.Server{Addr: os.Getenv("ANKIDESK_EDGE_ADDR"), Handler: handlerWithDownloads(target, downloads),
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
