// Command ankidesk-turn runs a relay with authenticated session admission.
package main

import (
	"context"
	"crypto/tls"
	"encoding/base64"
	"errors"
	"fmt"
	"net"
	"net/url"
	"os"
	"os/signal"
	"strconv"
	"syscall"

	"github.com/Qinwusui/AnkiDesk/server/internal/turnsrv"
)

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run() error {
	secret, err := base64.StdEncoding.DecodeString(os.Getenv("ANKIDESK_TURN_SECRET"))
	if err != nil || len(secret) < 16 {
		return errors.New("invalid TURN secret")
	}
	endpoint := os.Getenv("ANKIDESK_TURN_CONTROL_URL")
	u, err := url.Parse(endpoint)
	if err != nil || u.Scheme != "http" || u.User != nil || u.Hostname() != "127.0.0.1" || u.Port() == "" || u.Path != "" || u.RawQuery != "" || u.Fragment != "" {
		return errors.New("TURN control URL must be an HTTP IPv4 loopback origin")
	}
	token := os.Getenv("ANKIDESK_TURN_CONTROL_TOKEN")
	if len(token) < 32 {
		return errors.New("invalid TURN control token")
	}
	minPort, err := strconv.ParseUint(os.Getenv("ANKIDESK_TURN_RELAY_MIN"), 10, 16)
	if err != nil || minPort == 0 {
		return errors.New("invalid relay minimum")
	}
	maxPort, err := strconv.ParseUint(os.Getenv("ANKIDESK_TURN_RELAY_MAX"), 10, 16)
	if err != nil || maxPort < minPort {
		return errors.New("invalid relay maximum")
	}
	publicIP := os.Getenv("ANKIDESK_TURN_PUBLIC_IP")
	if ip := net.ParseIP(publicIP); ip == nil || ip.To4() == nil {
		return errors.New("public IPv4 required")
	}
	listen := os.Getenv("ANKIDESK_TURN_ADDR")
	if listen == "" {
		listen = ":5349"
	}
	tlsAddr := os.Getenv("ANKIDESK_TURN_TLS_LISTEN")
	var tlsConfig *tls.Config
	if tlsAddr != "" {
		cert, key := os.Getenv("ANKIDESK_TURN_TLS_CERT"), os.Getenv("ANKIDESK_TURN_TLS_KEY")
		if _, err := tls.LoadX509KeyPair(cert, key); err != nil {
			return fmt.Errorf("TURN certificate: %w", err)
		}
		tlsConfig = &tls.Config{MinVersion: tls.VersionTLS12, GetCertificate: func(*tls.ClientHelloInfo) (*tls.Certificate, error) {
			pair, err := tls.LoadX509KeyPair(cert, key)
			return &pair, err
		}}
	}
	srv, err := turnsrv.Start(turnsrv.Config{ListenAddr: listen, PublicIP: publicIP, TLSListenAddr: tlsAddr, TLSConfig: tlsConfig, EdgeStream: os.Getenv("ANKIDESK_TURN_EDGE_STREAM") == "1",
		RelayMin: uint16(minPort), RelayMax: uint16(maxPort), Secret: secret,
		IsSessionActive: turnsrv.RemoteSessionCheck(endpoint, token), AsyncAdmission: true})
	if err != nil {
		return err
	}
	defer func() { _ = srv.Close() }()
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
	defer stop()
	<-ctx.Done()
	return nil
}
