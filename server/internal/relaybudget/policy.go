// Package relaybudget is the PostgreSQL authority for pilot TURN admission.
// Signaling must still authenticate the initiator, validate session generations
// and peer capabilities, and deliver immediate STOP notifications on denial.
package relaybudget

import (
	"errors"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

// Application, supplier and emergency deadlines are intentionally independent.
const (
	AuthorizationTTL       = time.Minute
	CredentialTTL          = 10 * time.Minute
	OutageTTL              = 5 * time.Minute
	EmergencyTTL           = 30 * time.Minute
	emergencyBytes   int64 = 1_000_000_000_000
	stopBytes        int64 = 1_150_000_000_000
)

// ErrDenied is a policy rejection; ErrInvalid signals malformed input.
var (
	ErrDenied  = errors.New("relay authorization denied")
	ErrInvalid = errors.New("invalid relay ledger argument")
)

// Entry preserves the latest approval's expiry and revocation for operators.
type Entry struct {
	UserID               string     `json:"user_id"`
	Enabled              bool       `json:"enabled"`
	EmergencyPeriodStart *time.Time `json:"emergency_period_start,omitempty"`
	EmergencyApprovedAt  *time.Time `json:"emergency_approved_at,omitempty"`
	EmergencyExpiresAt   *time.Time `json:"emergency_expires_at,omitempty"`
	EmergencyRevokedAt   *time.Time `json:"emergency_revoked_at,omitempty"`
}

func (e Entry) emergency(start, now time.Time) bool {
	return e.Enabled && e.EmergencyPeriodStart != nil && e.EmergencyPeriodStart.Equal(start) &&
		e.EmergencyExpiresAt != nil && now.Before(*e.EmergencyExpiresAt) && e.EmergencyRevokedAt == nil
}

// failureStart accounts for a stopped collector even before any caller notices.
func failureStart(s turnusage.Snapshot, now time.Time) time.Time {
	at := now
	for _, candidate := range []time.Time{s.FailureSince, staleAt(s.Polled, 90*time.Second), staleAt(s.Through, 3*time.Minute)} {
		if !candidate.IsZero() && candidate.Before(at) {
			at = candidate
		}
	}
	return at
}

func staleAt(at time.Time, age time.Duration) time.Time {
	if at.IsZero() {
		return time.Time{}
	}
	return at.Add(age)
}

func earliest(times ...time.Time) time.Time {
	var out time.Time
	for _, at := range times {
		if !at.IsZero() && (out.IsZero() || at.Before(out)) {
			out = at
		}
	}
	return out
}
