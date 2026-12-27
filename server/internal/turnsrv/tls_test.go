package turnsrv

import (
	"crypto/tls"
	"crypto/x509"
	"github.com/pion/turn/v5"
	"net"
	"net/http"
	"net/http/httptest"
	"sync/atomic"
	"testing"
	"time"
)

func TestTLSRelaySessionGuard(t *testing.T) {
	pair := httptest.NewTLSServer(http.NotFoundHandler())
	defer pair.Close()
	roots := x509.NewCertPool()
	roots.AddCert(pair.Certificate())
	var active atomic.Bool
	active.Store(true)
	srv, err := Start(Config{ListenAddr: "127.0.0.1:0", PublicIP: "127.0.0.1", TLSListenAddr: "127.0.0.1:0", TLSConfig: &tls.Config{Certificates: pair.TLS.Certificates, MinVersion: tls.VersionTLS12}, Secret: []byte("test-only-token-not-a-real-secret-0000"), AsyncAdmission: true, IsSessionActive: func(id string) bool { return id == "abc" && active.Load() }})
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = srv.Close() }()
	if srv.SetTLSOrigin("other@localhost:443") == nil {
		t.Fatal("invalid origin accepted")
	}
	if err := srv.SetTLSOrigin(srv.tlsAddress); err != nil {
		t.Fatal(err)
	}
	ice := srv.IssueCredentials("abc", time.Hour)
	if len(ice.Urls) != 3 || ice.Urls[2] != "turns:"+srv.tlsAddress+"?transport=tcp" {
		t.Fatal("TLS URL not advertised")
	}
	for _, allow := range []bool{true, false} {
		active.Store(allow)
		conn, err := tls.DialWithDialer(&net.Dialer{Timeout: 3 * time.Second}, "tcp4", srv.tlsAddress, &tls.Config{RootCAs: roots, MinVersion: tls.VersionTLS12})
		if err != nil {
			t.Fatal(err)
		}
		client, err := turn.NewClient(&turn.ClientConfig{TURNServerAddr: srv.tlsAddress, Conn: turn.NewSTUNConn(conn), Username: ice.Username, Password: ice.Credential, Realm: turnRealm})
		if err != nil {
			t.Fatal(err)
		}
		if err := client.Listen(); err != nil {
			t.Fatal(err)
		}
		relay, err := client.Allocate()
		if (err == nil) != allow {
			t.Fatalf("active=%v, allocation error: %v", allow, err)
		}
		if relay != nil {
			peer, err := net.ListenPacket("udp4", "127.0.0.1:0")
			if err != nil {
				t.Fatal(err)
			}
			_ = peer.SetReadDeadline(time.Now().Add(3 * time.Second))
			if _, err = relay.WriteTo([]byte("data"), peer.LocalAddr()); err != nil {
				t.Fatal(err)
			}
			buf := make([]byte, 10)
			n, _, err := peer.ReadFrom(buf)
			if err != nil || string(buf[:n]) != "data" {
				t.Fatalf("relay data: %v", err)
			}
			_ = peer.Close()
			_ = relay.Close()
		}
		client.Close()
		_ = conn.Close()
	}
}
