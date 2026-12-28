package turnusage

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"strings"
	"time"

	"github.com/jackc/pgx/v5"
)

const usage = "usage: ankideskd turn-usage check|once|watch|status"

type settings struct {
	account        string
	anchor         time.Time
	confirmedEmpty bool
	client         *Cloudflare
}

func configure(mode string, env func(string) string) (settings, error) {
	var cfg settings
	cfg.account = strings.ToLower(strings.TrimSpace(env("ANKIDESK_CF_ACCOUNT_ID")))
	if mode != "check" {
		anchor, err := time.Parse("2006-01-02T15:04Z", env("ANKIDESK_CF_BILLING_ANCHOR"))
		if err != nil || anchor.IsZero() {
			return cfg, errors.New("set ANKIDESK_CF_BILLING_ANCHOR to a confirmed monthly UTC boundary, e.g. 2026-12-01T00:00Z")
		}
		cfg.anchor = anchor
	}
	if mode == "status" {
		if len(cfg.account) != 32 || strings.Trim(cfg.account, "0123456789abcdef") != "" {
			return cfg, errors.New("invalid ANKIDESK_CF_ACCOUNT_ID")
		}
		return cfg, nil
	}
	token := env("ANKIDESK_CF_ANALYTICS_TOKEN")
	if token == "" || token == env("ANKIDESK_CF_TURN_API_TOKEN") {
		return cfg, errors.New("a separate ANKIDESK_CF_ANALYTICS_TOKEN is required")
	}
	switch env("ANKIDESK_CF_EMPTY_IS_ZERO") {
	case "", "0":
	case "1":
		cfg.confirmedEmpty = true
	default:
		return cfg, errors.New("ANKIDESK_CF_EMPTY_IS_ZERO must be 0 or 1")
	}
	var err error
	cfg.client, err = NewCloudflare(cfg.account, token)
	return cfg, err
}

// Command runs as a separate read-only observer, never in the signaling path.
// check makes one last-day query and requires no database, TURN or JWT keys.
func Command(ctx context.Context, args []string, env func(string) string, out io.Writer) error {
	if len(args) != 1 {
		return errors.New(usage)
	}
	mode := args[0]
	switch mode {
	case "watch", "once", "status", "check":
	default:
		return errors.New(usage)
	}
	cfg, err := configure(mode, env)
	if err != nil {
		return err
	}
	return execute(ctx, mode, cfg, env("ANKIDESK_DATABASE_URL"), out)
}

func execute(ctx context.Context, mode string, cfg settings, url string, out io.Writer) error {
	enc := json.NewEncoder(out)
	if mode == "check" {
		end := time.Now().UTC().Add(-30 * time.Second).Truncate(time.Minute)
		start := end.Add(-24 * time.Hour)
		n, err := cfg.client.Egress(ctx, start, end)
		if err != nil {
			return err
		}
		return enc.Encode(map[string]any{"from": start, "through": end, "egress_bytes": n, "enforcing": false})
	}
	if url == "" {
		return errors.New("ANKIDESK_DATABASE_URL is required for TURN usage snapshots")
	}
	connect, cancel := context.WithTimeout(ctx, 10*time.Second)
	conn, err := pgx.Connect(connect, url)
	cancel()
	if err != nil {
		return errors.New("TURN monitor could not connect to PostgreSQL")
	}
	defer func() { _ = conn.Close(context.Background()) }()
	if mode != "status" {
		if err := lockCollector(ctx, conn); err != nil {
			return err
		}
	}
	first := true
	for {
		now := time.Now().UTC()
		start, end := Period(cfg.anchor, now)
		s, err := Load(ctx, conn, cfg.account, start, end)
		if err != nil {
			return err
		}
		if mode == "status" {
			if s.Polled.IsZero() {
				return errors.New("no TURN observation for this period")
			}
			return enc.Encode(s.Report(now))
		}
		before := s.Report(now)
		if first && mode == "watch" {
			s.Samples = 0
		}
		poll, cancel := context.WithTimeout(ctx, 60*time.Second)
		pollErr := s.Poll(poll, cfg.client, now, cfg.confirmedEmpty)
		cancel()
		if ctx.Err() != nil {
			return nil
		}
		// Never publish a late response as a new period.
		if !time.Now().Before(end) {
			first = true
			continue
		}
		if pollErr != nil && s.Polled != now {
			return pollErr
		}
		if err := save(ctx, conn, cfg.account, s); err != nil {
			return err
		}
		r := s.Report(time.Now().UTC())
		if mode == "once" {
			if err := enc.Encode(r); err != nil {
				return err
			}
			return pollErr
		}
		if first || r.State != before.State || r.Band != before.Band || r.Failure != before.Failure || !r.Reconciled.Equal(before.Reconciled) {
			r.Windows = nil
			if err := enc.Encode(r); err != nil {
				return err
			}
			if pollErr != nil {
				slog.Warn("TURN analytics observation failed", "reason", pollErr.Error())
			}
		}
		first = false
		select {
		case <-ctx.Done():
			return nil
		case <-time.After(pollInterval):
		}
	}
}
