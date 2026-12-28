package turnusage

import (
	"context"
	"errors"
	"math"
	"reflect"
	"testing"
	"time"
)

type sourceFunc func(time.Time, time.Time) (int64, error)

func (f sourceFunc) Egress(_ context.Context, a, b time.Time) (int64, error) { return f(a, b) }
func instant(s string) time.Time {
	d, err := time.Parse(time.RFC3339, s)
	if err != nil {
		panic(err)
	}
	return d
}
func initial() Snapshot {
	return Snapshot{Start: instant("2026-12-15T09:30:00Z"), End: instant("2027-01-15T09:30:00Z")}
}

func TestPeriodClampsToLastDayAndReturnsToAnchor(t *testing.T) {
	anchor := instant("2023-01-31T16:00:00Z")
	for _, tc := range [][3]string{
		{"2024-02-29T15:59:59Z", "2024-01-31T16:00:00Z", "2024-02-29T16:00:00Z"},
		{"2024-03-01T00:00:00+08:00", "2024-02-29T16:00:00Z", "2024-03-31T16:00:00Z"},
		{"2026-02-28T16:00:00Z", "2026-02-28T16:00:00Z", "2026-03-31T16:00:00Z"},
		{"2026-12-31T16:00:00Z", "2026-12-31T16:00:00Z", "2027-01-31T16:00:00Z"},
	} {
		a, b := Period(anchor, instant(tc[0]))
		if a != instant(tc[1]) || b != instant(tc[2]) {
			t.Errorf("%v => %v %v", tc[0], a, b)
		}
	}
}

func TestPollReplacesRecentWindowsAndReconcilesHistory(t *testing.T) {
	s := initial()
	now := s.Start.Add(49*time.Hour + 40*time.Second)
	calls := 0
	cursor := s.Start
	src := sourceFunc(func(a, b time.Time) (int64, error) {
		if a != cursor || !b.After(a) || b.Sub(a) > 24*time.Hour || b.Second() != 0 {
			t.Fatalf("gap or overlap %v %v %v", cursor, a, b)
		}
		cursor = b
		calls++
		return 400 * gb, nil
	})
	if err := s.Poll(t.Context(), src, now, false); err != nil {
		t.Fatal(err)
	}
	if calls != 3 || s.Through != now.Add(-40*time.Second) || s.Report(now).Band != "stop" || s.Samples != 1 || !s.valid() {
		t.Fatal(s)
	}
	cursor = s.Start.Add(48 * time.Hour)
	calls = 0
	if err := s.Poll(t.Context(), src, now.Add(10*time.Second), false); err != nil {
		t.Fatal(err)
	}
	if calls != 1 || s.Observed != 1200*gb || s.Samples != 1 {
		t.Fatal("duplicate cursor advanced or added twice")
	}
	cursor = s.Start.Add(48 * time.Hour)
	calls = 0
	if err := s.Poll(t.Context(), src, now.Add(time.Minute), false); err != nil {
		t.Fatal(err)
	}
	if s.Report(now.Add(time.Minute)).State != "healthy" || calls != 1 {
		t.Fatal("recovery requires two advancing observations")
	}
	now = now.Add(time.Hour)
	calls = 0
	if err := s.Poll(t.Context(), sourceFunc(func(_, _ time.Time) (int64, error) { calls++; return 1, nil }), now, false); err != nil {
		t.Fatal(err)
	}
	if calls != 3 || s.Observed != 3 || s.HighWater != 1200*gb || s.Report(now).Band != "stop" || s.Samples != 1 {
		t.Fatal(s)
	}
}

func TestNoPartialCommitAndFaultRestart(t *testing.T) {
	s := initial()
	now := s.Start.Add(24*time.Hour + 5*time.Minute)
	good := sourceFunc(func(_, _ time.Time) (int64, error) { return 100, nil })
	fail := sourceFunc(func(a, _ time.Time) (int64, error) {
		if a.Equal(s.Start) {
			return 1000, nil
		}
		return 0, ErrNoData
	})
	if err := s.Poll(t.Context(), good, now, false); err != nil {
		t.Fatal(err)
	}
	original := append([]Window(nil), s.Windows...)
	fault := now.Add(30 * time.Second)
	if err := s.Poll(t.Context(), fail, fault, true); !errors.Is(err, ErrNoData) || s.Report(fault).State != "unavailable" || !s.valid() {
		t.Fatal(s, err)
	}
	if !reflect.DeepEqual(s.Windows, original) || s.Observed != 200 {
		t.Fatal("partial snapshot replaced good data")
	}
	for i, src := range []sourceFunc{good, fail, good, good} {
		at := fault.Add(time.Duration(i+1) * time.Minute)
		err := s.Poll(t.Context(), src, at, false)
		if (i == 1) != (err != nil) {
			t.Fatal(i, err)
		}
		if i < 3 && (s.FailureSince != fault || s.Samples >= 2) {
			t.Fatal("restarted grace or premature recovery")
		}
		if i == 3 && (!s.FailureSince.IsZero() || s.Report(at).State != "healthy" || s.Report(at.Add(90*time.Second)).State != "stale") {
			t.Fatal("unexpected state", s)
		}
	}
}
func TestFirstSampleAndEmptySafety(t *testing.T) {
	s := initial()
	now := s.Start.Add(time.Minute)
	empty := sourceFunc(func(_, _ time.Time) (int64, error) { return 0, ErrNoData })
	if err := s.Poll(t.Context(), empty, now, true); err == nil || s.Report(now).Band != "unknown" || s.Report(now).EstimatedUSD != nil {
		t.Fatal(s)
	}
	now = now.Add(time.Minute)
	if err := s.Poll(t.Context(), empty, now, false); !errors.Is(err, ErrNoData) || !s.valid() {
		t.Fatal(s)
	}
	if err := s.Poll(t.Context(), empty, now, true); err != nil || !s.Windows[0].Empty || s.Samples != 1 {
		t.Fatal(s)
	}
	if err := s.Poll(t.Context(), empty, s.End, true); err == nil {
		t.Fatal("accepted ended cycle")
	}
	for _, n := range []int64{-1, math.MaxInt64} {
		s = initial()
		if err := s.Poll(t.Context(), sourceFunc(func(_, _ time.Time) (int64, error) { return n, nil }), now.Add(25*time.Hour), false); err == nil || s.HighWater != 0 {
			t.Fatal("invalid aggregate accepted")
		}
	}
}
func TestReportBoundaries(t *testing.T) {
	for _, tc := range []struct {
		n    int64
		band string
	}{{800*gb - 1, "normal"}, {800 * gb, "warning"}, {950 * gb, "critical"}, {1000 * gb, "emergency"}, {1150 * gb, "stop"}} {
		s := initial()
		now := s.Start.Add(time.Hour)
		if err := s.Poll(t.Context(), sourceFunc(func(_, _ time.Time) (int64, error) { return tc.n, nil }), now, false); err != nil {
			t.Fatal(err)
		}
		r := s.Report(now)
		if r.Band != tc.band || r.Enforcing || tc.band == "stop" && *r.EstimatedUSD != 7.5 {
			t.Fatal(r)
		}
	}
}
