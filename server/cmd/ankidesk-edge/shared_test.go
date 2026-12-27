package main

import (
	"bytes"
	"crypto/tls"
	"crypto/x509"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

func TestSharedTLSProtocols(t *testing.T) {
	seed := httptest.NewTLSServer(http.NotFoundHandler())
	defer seed.Close()
	roots := x509.NewCertPool()
	roots.AddCert(seed.Certificate())
	cfg := &tls.Config{RootCAs: roots, MinVersion: tls.VersionTLS12, ServerName: "127.0.0.1"}
	bind := func() net.Listener {
		l, e := net.Listen("tcp4", "127.0.0.1:0")
		if e != nil {
			t.Fatal(e)
		}
		t.Cleanup(func() { l.Close() })
		return l
	}
	ln, proxy := bind(), bind()
	srv := &http.Server{TLSConfig: &tls.Config{Certificates: seed.TLS.Certificates, MinVersion: tls.VersionTLS12}, Handler: http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(204) })}
	defer srv.Close()
	go serveShared(srv, ln, proxy.Addr().String())
	for _, h2 := range []bool{false, true} {
		tr := &http.Transport{TLSClientConfig: cfg.Clone(), ForceAttemptHTTP2: h2}
		cl := http.Client{Transport: tr, Timeout: time.Second * 3}
		resp, err := cl.Get("https://" + ln.Addr().String())
		if err != nil {
			t.Fatalf("h2=%v: %v", h2, err)
		}
		resp.Body.Close()
		tr.CloseIdleConnections()
		if resp.StatusCode != 204 || (resp.ProtoMajor == 2) != h2 {
			t.Fatalf("%v %v", resp.StatusCode, resp.Proto)
		}
	}
	dial := func(proto ...string) *tls.Conn {
		cc := cfg.Clone()
		cc.NextProtos = proto
		c, e := tls.Dial("tcp4", ln.Addr().String(), cc)
		if e != nil {
			t.Fatal(e)
		}
		c.SetDeadline(time.Now().Add(3 * time.Second))
		return c
	}
	invalid := dial()
	invalid.Write(make([]byte, 20))
	if n, e := invalid.Read(make([]byte, 1)); e == nil || n != 0 {
		t.Fatal("invalid TURN accepted")
	}
	invalid.Close()
	for _, alpn := range [][]string{nil, {"stun.turn"}} {
		c := dial(alpn...)
		go func() {
			b, e := proxy.Accept()
			if e == nil {
				defer b.Close()
				io.Copy(b, b)
			}
		}()
		p := []byte{0, 3, 0, 0, 0x21, 0x12, 0xa4, 0x42, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}
		c.Write(p[:1])
		c.Write(p[1:])
		buf := make([]byte, len(p))
		if _, e := io.ReadFull(c, buf); e != nil || !bytes.Equal(buf, p) {
			t.Fatalf("TURN stream %v: %v", alpn, e)
		}
		c.Close()
	}
}
