// Package turnusage observes account-wide Cloudflare TURN egress. It never
// issues credentials or changes the admission policy of a live session.
package turnusage

import (
	"context"
	"errors"
	"math"
	"time"
)

const (
	pollInterval       = 30 * time.Second
	staleAfter         = 3 * pollInterval
	reconcile          = time.Hour
	gb           int64 = 1_000_000_000
)

// Source returns a single non-overlapping aggregate, not a counter delta.
type Source interface {
	Egress(ctx context.Context, start, end time.Time) (int64, error)
}

// Period repeats the confirmed UTC billing anniversary, clamping (not rolling
// over) an absent day of month, including in leap years.
func Period(anchor, now time.Time) (time.Time, time.Time) {
	now = now.UTC()
	boundary := func(offset int) time.Time {
		month := now.Month() + time.Month(offset)
		last := time.Date(now.Year(), month+1, 0, 0, 0, 0, 0, time.UTC).Day()
		return time.Date(now.Year(), month, min(anchor.Day(), last), anchor.Hour(), anchor.Minute(), 0, 0, time.UTC)
	}
	start := boundary(0)
	if now.Before(start) {
		return boundary(-1), start
	}
	return start, boundary(1)
}

// Window stores the last observation for [Start,End). Empty is not evidence
// of zero unless the operator has verified that behavior on this account.
type Window struct {
	Start time.Time `json:"start"`
	End   time.Time `json:"end"`
	Bytes int64     `json:"bytes"`
	Empty bool      `json:"empty,omitempty"`
}

// Snapshot is persisted as a unit: partial refreshes cannot replace prior data.
type Snapshot struct {
	Start        time.Time `json:"period_start"`
	End          time.Time `json:"period_end"`
	Polled       time.Time `json:"polled_at"`
	Through      time.Time `json:"through"`
	Reconciled   time.Time `json:"reconciled_at"`
	FailureSince time.Time `json:"failure_since"`
	Failure      string    `json:"failure,omitempty"`
	Samples      int       `json:"consecutive_samples"`
	Observed     int64     `json:"observed_bytes"`
	HighWater    int64     `json:"high_water_bytes"`
	Windows      []Window  `json:"windows"`
}

// Report exposes no account identifier or credentials. Predicted bands are
// advisory only. An incomplete result must not be displayed as zero usage.
type Report struct {
	Snapshot
	State          string   `json:"state"`
	Band           string   `json:"observed_band"`
	EstimatedUSD   *float64 `json:"estimated_usd"`
	HasObservation bool     `json:"has_observation"`
	Enforcing      bool     `json:"enforcing"`
}

// Report evaluates freshness at read time, even if the poller has stopped.
func (s Snapshot) Report(now time.Time) Report {
	r := Report{Snapshot: s, State: "recovering", Band: "unknown"}
	switch {
	case now.Before(s.Start) || !now.Before(s.End):
		r.State = "outside_period"
	case s.Polled.IsZero() || now.Before(s.Polled) || now.Sub(s.Polled) >= staleAfter:
		r.State = "stale"
	case s.Failure != "":
		r.State = "unavailable"
	case s.Through.IsZero() || now.Sub(s.Through) > 3*time.Minute:
		r.State = "stale"
	case s.Samples >= 2:
		r.State = "healthy"
	}
	if s.Through.IsZero() {
		return r
	}
	r.HasObservation = true
	switch {
	case s.HighWater >= 1150*gb:
		r.Band = "stop"
	case s.HighWater >= 1000*gb:
		r.Band = "emergency"
	case s.HighWater >= 950*gb:
		r.Band = "critical"
	case s.HighWater >= 800*gb:
		r.Band = "warning"
	default:
		r.Band = "normal"
	}
	cost := float64(max(0, s.Observed-1000*gb)) / float64(gb) * 0.05
	r.EstimatedUSD = &cost
	return r
}

func (s *Snapshot) fail(at time.Time, reason string) {
	s.Polled = at
	if s.FailureSince.IsZero() {
		s.FailureSince = at
	}
	s.Samples = 0
	s.Failure = reason
}

// Poll replaces recent aggregates, reconciling the entire period hourly. The
// 30s reporting delay is in addition to discarding any unfinished minute.
func (s *Snapshot) Poll(ctx context.Context, src Source, now time.Time, confirmedEmpty bool) error {
	now = now.UTC()
	if now.Before(s.Start) || !now.Before(s.End) || now.Before(s.Polled) {
		return errors.New("clock outside usage period or moved backwards")
	}
	if !s.Polled.IsZero() && now.Sub(s.Polled) >= staleAfter {
		s.fail(s.Polled.Add(staleAfter), "stale")
	}
	through := now.Add(-30 * time.Second).Truncate(time.Minute)
	if !through.After(s.Start) || through.Before(s.Through) {
		s.fail(now, "no_complete_window")
		return errors.New(s.Failure)
	}
	full := s.Reconciled.IsZero() || now.Sub(s.Reconciled) >= reconcile
	var windows []Window
	var total int64
	for start := s.Start; start.Before(through); {
		end := minTime(start.Add(24*time.Hour), through)
		w := Window{Start: start, End: end}
		i := len(windows)
		if !full && end.Before(through.Add(-10*time.Minute)) && i < len(s.Windows) &&
			s.Windows[i].Start.Equal(start) && s.Windows[i].End.Equal(end) &&
			(!s.Windows[i].Empty || confirmedEmpty) {
			w = s.Windows[i]
		} else {
			n, err := src.Egress(ctx, start, end)
			if errors.Is(err, ErrNoData) && confirmedEmpty && (i >= len(s.Windows) || s.Windows[i].Bytes == 0) {
				w.Empty = true
			} else if err != nil {
				reason := "query_failed"
				if errors.Is(err, ErrNoData) {
					reason = "unverified_empty"
				}
				s.fail(now, reason)
				return err
			} else {
				w.Bytes = n
			}
		}
		if w.Bytes < 0 || w.Bytes > math.MaxInt64-total {
			s.fail(now, "invalid_total")
			return errors.New(s.Failure)
		}
		total += w.Bytes
		windows = append(windows, w)
		start = end
	}
	if full {
		s.Reconciled = now
	}
	if through.After(s.Through) {
		s.Samples = min(2, s.Samples+1)
	}
	s.Polled, s.Through, s.Failure = now, through, ""
	if s.Samples == 2 {
		s.FailureSince = time.Time{}
	}
	s.Observed, s.HighWater, s.Windows = total, max(s.HighWater, total), windows
	return nil
}

func minTime(a, b time.Time) time.Time {
	if a.Before(b) {
		return a
	}
	return b
}
