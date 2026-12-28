package signal

import (
	"context"
	"crypto/rand"
	"encoding/json"
	"fmt"
	"net/netip"
	"strings"
	"time"

	"github.com/jackc/pgx/v5/pgtype"
	"github.com/jackc/pgx/v5/pgxpool"

	signalv1 "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/store/db"
)

const (
	connectLimitPerMinute = 20
	pingIntervalSeconds   = 15
	helloTimeout          = 10 * time.Second
	connectAcceptTimeout  = 35 * time.Second
	relayCredentialTTL    = 12 * time.Hour
	maxFrameBytes         = 1 << 20
	outboundQueueSize     = 128
	challengeBytes        = 32
)

// SessionStore persists connect session lifecycle and security audit rows.
type SessionStore interface {
	CreateSession(ctx context.Context, sessionID, userID, controllerID, hostID string) error
	EndSession(ctx context.Context, sessionID, reason string) error
	Audit(ctx context.Context, userID, deviceID, eventType string, meta map[string]any) error
}

// PGStore backs SessionStore with PostgreSQL queries.
type PGStore struct {
	q *db.Queries
}

// NewPGStore returns a PostgreSQL-backed SessionStore.
func NewPGStore(pool *pgxpool.Pool) *PGStore {
	return &PGStore{q: db.New(pool)}
}

// CreateSession inserts a new connect_sessions row.
func (s *PGStore) CreateSession(ctx context.Context, sessionID, userID, controllerID, hostID string) error {
	sid, err := scanUUID(sessionID)
	if err != nil {
		return err
	}
	uid, err := scanUUID(userID)
	if err != nil {
		return err
	}
	cid, err := scanUUID(controllerID)
	if err != nil {
		return err
	}
	hid, err := scanUUID(hostID)
	if err != nil {
		return err
	}
	_, err = s.q.CreateConnectSession(ctx, db.CreateConnectSessionParams{
		ID:                 sid,
		UserID:             uid,
		ControllerDeviceID: cid,
		HostDeviceID:       hid,
	})
	return err
}

// EndSession marks a connect_sessions row as ended with reason.
func (s *PGStore) EndSession(ctx context.Context, sessionID, reason string) error {
	sid, err := scanUUID(sessionID)
	if err != nil {
		return err
	}
	_, err = s.q.EndConnectSession(ctx, db.EndConnectSessionParams{
		ID:        sid,
		EndReason: &reason,
	})
	return err
}

// Audit inserts an audit_events row for userID/deviceID.
func (s *PGStore) Audit(ctx context.Context, userID, deviceID, eventType string, meta map[string]any) error {
	var uid, did pgtype.UUID
	if userID != "" {
		u, err := scanUUID(userID)
		if err != nil {
			return err
		}
		uid = u
	}
	if deviceID != "" {
		d, err := scanUUID(deviceID)
		if err != nil {
			return err
		}
		did = d
	}
	rawMeta := json.RawMessage("{}")
	if len(meta) > 0 {
		encoded, err := json.Marshal(meta)
		if err != nil {
			return err
		}
		rawMeta = encoded
	}
	return s.q.CreateAuditEvent(ctx, db.CreateAuditEventParams{
		UserID:   uid,
		DeviceID: did,
		Type:     eventType,
		Meta:     rawMeta,
	})
}

func scanUUID(raw string) (pgtype.UUID, error) {
	var id pgtype.UUID
	if err := id.Scan(strings.TrimSpace(raw)); err != nil || !id.Valid {
		return pgtype.UUID{}, fmt.Errorf("signal: invalid uuid %q", raw)
	}
	return id, nil
}

func randomNonce() ([]byte, error) {
	buf := make([]byte, challengeBytes)
	if _, err := rand.Read(buf); err != nil {
		return nil, fmt.Errorf("signal: generating challenge nonce: %w", err)
	}
	return buf, nil
}

// tamperSDPFingerprint flips a nibble in the first SHA-256 fingerprint line for MITM verification tests.
func tamperSDPFingerprint(sdp string) string {
	const prefix = "a=fingerprint:sha-256 "
	lines := strings.Split(sdp, "\n")
	for i, line := range lines {
		clean := strings.TrimSuffix(line, "\r")
		if strings.HasPrefix(clean, prefix) && len(clean) > len(prefix)+2 {
			suffix := "\r"
			if clean == line {
				suffix = ""
			}
			tail := clean[len(clean)-2:]
			replacement := "AA"
			if strings.EqualFold(tail, "AA") {
				replacement = "AB"
			}
			lines[i] = clean[:len(clean)-2] + replacement + suffix
			break
		}
	}
	return strings.Join(lines, "\n")
}

func endReasonToDB(reason signalv1.EndReason) string {
	switch reason {
	case signalv1.EndReason_END_REASON_PEER_CLOSED:
		return "peer_closed"
	case signalv1.EndReason_END_REASON_REJECTED:
		return "rejected"
	case signalv1.EndReason_END_REASON_TARGET_OFFLINE:
		return "target_offline"
	case signalv1.EndReason_END_REASON_TIMEOUT:
		return "timeout"
	case signalv1.EndReason_END_REASON_NOT_AUTHORIZED:
		return "not_authorized"
	case signalv1.EndReason_END_REASON_HOST_BUSY:
		return "host_busy"
	case signalv1.EndReason_END_REASON_RELAY_DENIED:
		return "relay_denied"
	case signalv1.EndReason_END_REASON_CODE_DISABLED:
		return "code_disabled"
	default:
		return "closed"
	}
}

func remoteAddrHost(remoteAddr string) netip.Addr {
	addr, err := netip.ParseAddrPort(strings.TrimSpace(remoteAddr))
	if err == nil {
		return addr.Addr()
	}
	ip, err := netip.ParseAddr(strings.TrimSpace(remoteAddr))
	if err == nil {
		return ip
	}
	return netip.Addr{}
}
