package relaybudget

import (
	"errors"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

func TestFailureClock(t *testing.T) {
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	for _, tt := range []struct {
		name string
		s    turnusage.Snapshot
		want time.Time
	}{
		{"missing", turnusage.Snapshot{}, now},
		{"explicit", turnusage.Snapshot{FailureSince: now.Add(-4 * time.Minute)}, now.Add(-4 * time.Minute)},
		{"stopped collector", turnusage.Snapshot{Polled: now.Add(-3 * time.Minute), Through: now.Add(-4 * time.Minute)}, now.Add(-90 * time.Second)},
		{"lagging coverage", turnusage.Snapshot{Polled: now, Through: now.Add(-4 * time.Minute)}, now.Add(-time.Minute)},
		{"one success retains failure", turnusage.Snapshot{Polled: now, Through: now.Add(-time.Minute), Samples: 1, FailureSince: now.Add(-4 * time.Minute)}, now.Add(-4 * time.Minute)},
	} {
		t.Run(tt.name, func(t *testing.T) {
			if got := failureStart(tt.s, now); !got.Equal(tt.want) {
				t.Fatalf("got %s want %s", got, tt.want)
			}
		})
	}
}

func TestEmergencyEligibilityAndDeadlines(t *testing.T) {
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	start := now.Add(-time.Hour)
	expiry := now.Add(30 * time.Minute)
	e := Entry{Enabled: true, EmergencyPeriodStart: &start, EmergencyExpiresAt: &expiry}
	if !e.emergency(start, now) || e.emergency(start, expiry) || e.emergency(start.Add(time.Hour), now) {
		t.Fatal("period or strict expiry ignored")
	}
	e.EmergencyRevokedAt = &now
	if e.emergency(start, now) {
		t.Fatal("revocation ignored")
	}
	e.EmergencyRevokedAt = nil
	e.Enabled = false
	if e.emergency(start, now) {
		t.Fatal("allowlist ignored")
	}
	// All clocks are absolute: successive requests cannot move a hard cap.
	bound := now.Add(15 * time.Second)
	for _, offset := range []time.Duration{0, 5 * time.Second, 14 * time.Second} {
		if got := earliest(now.Add(offset+AuthorizationTTL), expiry, bound); !got.Equal(bound) {
			t.Fatal("hard deadline extended")
		}
	}
	if !errors.Is(deny("stop"), ErrDenied) {
		t.Fatal("denial sentinel lost")
	}
}

func TestInvalidArgumentsWithoutDatabase(t *testing.T) {
	s := New(nil, "", time.Time{})
	ctx := t.Context()
	if _, err := s.Reserve(ctx, "sid", "invalid"); !errors.Is(err, ErrInvalid) {
		t.Fatal(err)
	}
	if _, err := s.Activate(ctx, "invalid", "handle"); !errors.Is(err, ErrInvalid) {
		t.Fatal(err)
	}
	if _, err := s.Check(ctx, "invalid"); !errors.Is(err, ErrInvalid) {
		t.Fatal(err)
	}
	if err := s.Admin(ctx, "actor", "other", "invalid", "reason"); !errors.Is(err, ErrInvalid) {
		t.Fatal(err)
	}
	if err := s.Queue(ctx, ""); !errors.Is(err, ErrInvalid) {
		t.Fatal(err)
	}
	if _, err := s.List(ctx); !errors.Is(err, ErrInvalid) {
		t.Fatal(err)
	}
}

func TestAuthorizationClocks(t *testing.T) {
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	for _, tt := range []struct {
		name                                           string
		renew                                          bool
		current, period, credential, emergency, outage time.Duration
		want                                           time.Duration
	}{
		{"check does not renew", false, 20 * time.Second, time.Hour, 10 * time.Minute, 0, 0, 20 * time.Second},
		{"client renew", true, 20 * time.Second, time.Hour, 10 * time.Minute, 0, 0, time.Minute},
		{"emergency cap", true, 20 * time.Second, time.Hour, 10 * time.Minute, 15 * time.Second, 0, 15 * time.Second},
		{"outage cap", true, 20 * time.Second, time.Hour, 10 * time.Minute, 0, -4*time.Minute - 45*time.Second, 15 * time.Second},
		{"period cap", true, 20 * time.Second, 10 * time.Second, 10 * time.Minute, 0, 0, 10 * time.Second},
		{"credential cap", true, 20 * time.Second, time.Hour, 5 * time.Second, 0, 0, 5 * time.Second},
		{"check shortened", false, 20 * time.Second, time.Hour, 10 * time.Minute, 3 * time.Second, 0, 3 * time.Second},
	} {
		t.Run(tt.name, func(t *testing.T) {
			l := &ledger{now: now, end: now.Add(tt.period)}
			r := session{deadline: now.Add(tt.current)}
			if tt.emergency != 0 {
				at := now.Add(tt.emergency)
				r.emergency = &at
			}
			if tt.outage != 0 {
				at := now.Add(tt.outage)
				l.outage = &at
			}
			if got := r.authorization(l, now.Add(tt.credential), tt.renew); !got.Equal(now.Add(tt.want)) {
				t.Fatalf("got %s want %s", got, now.Add(tt.want))
			}
		})
	}
}
