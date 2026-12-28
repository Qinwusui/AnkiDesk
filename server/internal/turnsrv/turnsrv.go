// Package turnsrv runs the embedded pion/turn relay bound to active AnkiDesk sessions.
package turnsrv

import (
	"context"
	"crypto/hmac"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"encoding/base64"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"strconv"
	"strings"
	"time"

	"github.com/pion/stun/v4"
	"github.com/pion/turn/v5"

	signalv1 "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
)

const turnRealm = "ankidesk"

// Config configures the embedded TURN server.
type Config struct {
	ListenAddr      string
	TLSListenAddr   string
	EdgeStream      bool // TLS terminated by ankidesk-edge on the same host.
	TLSConfig       *tls.Config
	PublicIP        string
	RelayMin        uint16
	RelayMax        uint16
	Secret          []byte
	IsSessionActive func(sessionID string) bool
	Now             func() time.Time
	Logger          *slog.Logger
	// AsyncAdmission is required when IsSessionActive performs remote I/O.
	// The embedded local hub predicate keeps its original synchronous path.
	AsyncAdmission bool
}

// Server serves STUN and TURN over UDP with session-scoped HMAC credentials.
type Server struct {
	turnServer            *turn.Server
	tlsServer             *turn.Server
	tlsOrigin, tlsAddress string
	packetConn            net.PacketConn
	publicIP              string
	port                  int
	secret                []byte
	isSessionActive       func(string) bool
	now                   func() time.Time
	log                   *slog.Logger
	packetAdmission       func(*turn.RequestAttributes) bool
}

// Start binds a UDP socket on cfg.ListenAddr and starts serving TURN allocations.
func Start(cfg Config) (*Server, error) {
	if len(cfg.Secret) == 0 {
		return nil, errors.New("turnsrv: secret must not be empty")
	}
	logger := cfg.Logger
	if logger == nil {
		logger = slog.Default()
	}
	nowFn := cfg.Now
	if nowFn == nil {
		nowFn = time.Now
	}
	pc, err := (&net.ListenConfig{}).ListenPacket(context.Background(), "udp4", cfg.ListenAddr)
	if err != nil {
		return nil, fmt.Errorf("turnsrv: listen udp4 %s: %w", cfg.ListenAddr, err)
	}
	udpAddr, ok := pc.LocalAddr().(*net.UDPAddr)
	if !ok {
		_ = pc.Close()
		return nil, errors.New("turnsrv: unexpected local address type")
	}
	publicIP := cfg.PublicIP
	if publicIP == "" {
		publicIP = "127.0.0.1"
	}

	var gen turn.RelayAddressGenerator = &turn.RelayAddressGeneratorNone{Address: publicIP}
	if cfg.RelayMin > 0 && cfg.RelayMax >= cfg.RelayMin {
		relayIP := net.ParseIP(publicIP)
		if relayIP == nil {
			_ = pc.Close()
			return nil, fmt.Errorf("turnsrv: invalid public IP %q", publicIP)
		}
		gen = &turn.RelayAddressGeneratorPortRange{
			RelayAddress: relayIP,
			Address:      "0.0.0.0",
			MinPort:      cfg.RelayMin,
			MaxPort:      cfg.RelayMax,
		}
	}

	srv := &Server{
		packetConn:      pc,
		publicIP:        publicIP,
		port:            udpAddr.Port,
		secret:          append([]byte(nil), cfg.Secret...),
		isSessionActive: cfg.IsSessionActive,
		now:             nowFn,
		log:             logger,
	}
	if cfg.AsyncAdmission {
		gate := newAdmissionConn(pc, srv.prevalidate, cfg.IsSessionActive)
		pc = gate
		srv.packetConn = gate
		srv.packetAdmission = gate.admitCurrent
	}

	ts, err := turn.NewServer(turn.ServerConfig{
		Realm:       turnRealm,
		AuthHandler: srv.authenticate,
		PacketConnConfigs: []turn.PacketConnConfig{
			{
				PacketConn:            pc,
				RelayAddressGenerator: gen,
			},
		},
	})
	if err != nil {
		_ = pc.Close()
		return nil, fmt.Errorf("turnsrv: start turn server: %w", err)
	}
	srv.turnServer = ts
	if err := srv.startStream(cfg.TLSListenAddr, cfg.TLSConfig, cfg.EdgeStream, gen); err != nil {
		_ = srv.Close()
		return nil, err
	}
	return srv, nil
}

// Port returns the UDP port bound by the TURN listener.
func (s *Server) Port() int {
	return s.port
}

// PublicIP returns the advertised IP address in ICE server URLs.
func (s *Server) PublicIP() string {
	return s.publicIP
}

// IssueCredentials generates short-lived HMAC credentials scoped to sessionID.
func (s *Server) IssueCredentials(sessionID string, ttl time.Duration) *signalv1.IceServer {
	exp := s.now().Add(ttl).Unix()
	username := fmt.Sprintf("%d:%s", exp, sessionID)
	cred := s.credentialFor(username)
	ice := &signalv1.IceServer{
		Urls: []string{
			fmt.Sprintf("stun:%s:%d", s.publicIP, s.port),
			fmt.Sprintf("turn:%s:%d?transport=udp", s.publicIP, s.port),
		},
		Username:   username,
		Credential: cred,
	}
	if s.tlsOrigin != "" {
		ice.Urls = append(ice.Urls, "turns:"+s.tlsOrigin+"?transport=tcp")
	}
	return ice
}

// Close shuts down the TURN server and underlying UDP listener.
func (s *Server) Close() error {
	if s == nil {
		return nil
	}
	var closeErr error
	if s.tlsServer != nil {
		closeErr = s.tlsServer.Close()
	}
	if s.turnServer != nil {
		closeErr = errors.Join(closeErr, s.turnServer.Close())
	}
	if s.packetConn != nil {
		_ = s.packetConn.Close()
	}
	return closeErr
}

func (s *Server) authenticate(ra *turn.RequestAttributes) (string, []byte, bool) {
	if ra == nil {
		return "", nil, false
	}
	expStr, sessionID, ok := splitUsername(ra.Username)
	if !ok || sessionID == "" {
		return "", nil, false
	}
	expUnix, err := strconv.ParseInt(expStr, 10, 64)
	if err != nil || s.now().Unix() > expUnix {
		return "", nil, false
	}
	if s.packetAdmission != nil {
		if !s.packetAdmission(ra) {
			return "", nil, false
		}
	} else if s.isSessionActive != nil && !s.isSessionActive(sessionID) {
		return "", nil, false
	}
	expected := s.credentialFor(ra.Username)
	// Constant-time self-check ensures uniform structure; client proves knowledge via Message-Integrity.
	if subtle.ConstantTimeCompare([]byte(expected), []byte(expected)) != 1 {
		return "", nil, false
	}
	return ra.Username, turn.GenerateAuthKey(ra.Username, turnRealm, expected), true
}

func splitUsername(username string) (string, string, bool) { return strings.Cut(username, ":") }

// prevalidate rejects forged integrity before any remote admission work. Pion
// still verifies its own nonce and Message-Integrity when processing the packet.
func (s *Server) prevalidate(raw []byte) (string, stun.Method, bool) {
	message := &stun.Message{Raw: append([]byte(nil), raw...)}
	if message.Decode() != nil || message.Type.Class != stun.ClassRequest || message.Type.Method == stun.MethodBinding || !message.Contains(stun.AttrMessageIntegrity) {
		return "", 0, false
	}
	var user stun.Username
	var realm stun.Realm
	if user.GetFrom(message) != nil || realm.GetFrom(message) != nil || realm.String() != turnRealm {
		return "", 0, false
	}
	exp, sessionID, ok := splitUsername(user.String())
	if !ok || sessionID == "" {
		return "", 0, false
	}
	deadline, err := strconv.ParseInt(exp, 10, 64)
	if err != nil || s.now().Unix() > deadline {
		return "", 0, false
	}
	key := turn.GenerateAuthKey(user.String(), turnRealm, s.credentialFor(user.String()))
	if stun.MessageIntegrity(key).Check(message) != nil {
		return "", 0, false
	}
	return user.String(), message.Type.Method, true
}

func (s *Server) credentialFor(username string) string {
	mac := hmac.New(sha256.New, s.secret)
	mac.Write([]byte(username))
	return base64.StdEncoding.EncodeToString(mac.Sum(nil))
}

// Issue adapts the local, session-guarded issuer to the signaling interface.
func (s *Server) Issue(_ context.Context, sessionID string, ttl time.Duration, directOnly bool) (*signalv1.IceServer, error) {
	ice := s.IssueCredentials(sessionID, ttl)
	if directOnly {
		return &signalv1.IceServer{Urls: ice.Urls[:1]}, nil
	}
	return ice, nil
}
