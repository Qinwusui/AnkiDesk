package relaybudget

import (
	"context"
	"errors"
	"fmt"
	"os"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/google/uuid"
	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

type fixture struct {
	t    *testing.T
	s    *Store
	pool *pgxpool.Pool
	now  time.Time
	user string
}

// Only the explicit scratch URL is used. Every test creates an isolated schema
// and drops exactly that schema. No shared rows, production URLs or migrations
// on the public schema are touched.
func scratch(t *testing.T) *fixture {
	t.Helper()
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("requires scratch PostgreSQL: ANKIDESK_TEST_DATABASE_URL")
	}
	ctx := t.Context()
	admin, err := pgx.Connect(ctx, url)
	if err != nil {
		t.Fatal(err)
	}
	schema := "relay_test_" + strings.ReplaceAll(uuid.NewString(), "-", "")
	quoted := pgx.Identifier{schema}.Sanitize()
	if _, err = admin.Exec(ctx, "CREATE SCHEMA "+quoted); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		_, _ = admin.Exec(context.Background(), "DROP SCHEMA "+quoted+" CASCADE")
		_ = admin.Close(context.Background())
	})
	cfg, err := pgxpool.ParseConfig(url)
	if err != nil {
		t.Fatal(err)
	}
	cfg.ConnConfig.RuntimeParams["search_path"] = schema
	cfg.MaxConns = 8
	pool, err := pgxpool.NewWithConfig(ctx, cfg)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(pool.Close)
	if _, err = pool.Exec(ctx, `CREATE TABLE users(id uuid PRIMARY KEY,email_verified_at timestamptz,disabled_at timestamptz)`); err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"00003_turn_usage.sql", "00004_relay_budget.sql"} {
		data, err := os.ReadFile("../store/migrations/" + name) // #nosec G304 -- fixed test migration names above
		if err != nil {
			t.Fatal(err)
		}
		up := strings.Split(string(data), "-- +goose Down")[0]
		if _, err = pool.Exec(ctx, up); err != nil {
			t.Fatal(err)
		}
	}
	f := &fixture{t: t, pool: pool, now: time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC), user: uuid.NewString()}
	f.s = New(pool, "scratch-account", f.now.Add(-2*time.Hour))
	f.s.now = func() time.Time { return f.now }
	f.exec(`INSERT INTO users(id,email_verified_at) VALUES ($1::uuid,$2)`, f.user, f.now)
	f.snapshot(0, 2, "", time.Time{})
	if err = f.s.Admin(ctx, "test", "add", f.user, "fixture"); err != nil {
		t.Fatal(err)
	}
	return f
}

func (f *fixture) exec(sql string, args ...any) {
	f.t.Helper()
	if _, err := f.pool.Exec(f.t.Context(), sql, args...); err != nil {
		f.t.Fatal(err)
	}
}

func (f *fixture) snapshot(high int64, samples int, failure string, since time.Time) {
	f.t.Helper()
	start, end := turnusage.Period(f.s.anchor, f.now)
	through := f.now.Add(-time.Minute)
	s := turnusage.Snapshot{Start: start, End: end, Polled: f.now, Through: through, Reconciled: f.now, Samples: samples, HighWater: high, Failure: failure, FailureSince: since}
	for at := start; at.Before(through); {
		until := earliest(at.Add(24*time.Hour), through)
		s.Windows = append(s.Windows, turnusage.Window{Start: at, End: until})
		at = until
	}
	f.exec(`INSERT INTO turn_usage_snapshots(account_id,period_start,snapshot) VALUES ($1,$2,$3)
	 ON CONFLICT (account_id,period_start) DO UPDATE SET snapshot=excluded.snapshot`, f.s.account, start, s)
}

func (f *fixture) reserve(sid string) string {
	f.t.Helper()
	token, err := f.s.Reserve(f.t.Context(), sid, f.user)
	if err != nil {
		f.t.Fatal(err)
	}
	return token
}
func (f *fixture) activate(token, handle string) time.Time {
	f.t.Helper()
	deadline, err := f.s.Activate(f.t.Context(), token, handle)
	if err != nil {
		f.t.Fatal(err)
	}
	return deadline
}
func (f *fixture) pending() []string {
	f.t.Helper()
	out, err := f.s.Pending(f.t.Context())
	if err != nil {
		f.t.Fatal(err)
	}
	return out
}
func denied(t *testing.T, err error) {
	t.Helper()
	if !errors.Is(err, ErrDenied) {
		t.Fatalf("want policy denial, got %v", err)
	}
}

func TestIntegrationAtomicSlots(t *testing.T) {
	for _, emergency := range []bool{false, true} {
		t.Run(fmt.Sprint(emergency), func(t *testing.T) {
			f := scratch(t)
			ctx := t.Context()
			limit := 2
			if emergency {
				f.snapshot(emergencyBytes, 2, "", time.Time{})
				if err := f.s.Admin(ctx, "test", "grant", f.user, "outage"); err != nil {
					t.Fatal(err)
				}
				limit = 1
			}
			type result struct {
				token string
				err   error
			}
			results := make(chan result, 3)
			var wg sync.WaitGroup
			for i := range 3 {
				wg.Go(func() {
					// Separate Store instances prove this is not a process-local mutex.
					s := New(f.pool, f.s.account, f.s.anchor)
					s.now = f.s.now
					token, err := s.Reserve(ctx, fmt.Sprint(i), f.user)
					results <- result{token, err}
				})
			}
			wg.Wait()
			close(results)
			accepted := 0
			var one string
			for r := range results {
				if r.err == nil {
					accepted++
					one = r.token
				} else {
					denied(t, r.err)
				}
			}
			if accepted != limit {
				t.Fatalf("accepted %d want %d", accepted, limit)
			}
			var sid string
			if err := f.pool.QueryRow(ctx, `SELECT session_id FROM relay_budget_sessions WHERE token=$1::uuid`, one).Scan(&sid); err != nil {
				t.Fatal(err)
			}
			if again := f.reserve(sid); again != one {
				t.Fatal("same session consumed a new token")
			}
			if err := f.s.Release(ctx, one); err != nil {
				t.Fatal(err)
			}
			f.reserve("replacement")
		})
	}
}

func TestIntegrationThresholdsAndDelayedIssuance(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	active, reserved := f.reserve("active"), f.reserve("issuing")
	f.activate(active, "normal")
	// One trusted sample at the line stops normal sessions immediately.
	f.snapshot(emergencyBytes, 1, "", time.Time{})
	_, err := f.s.Check(ctx, active)
	denied(t, err)
	_, err = f.s.Activate(ctx, reserved, "late")
	denied(t, err)
	queued := f.pending()
	if !slices.Contains(queued, "normal") || !slices.Contains(queued, "late") {
		t.Fatal(queued)
	}
	// A lower observation after restart cannot reopen the normal band.
	f.snapshot(0, 2, "", time.Time{})
	restarted := New(f.pool, f.s.account, f.s.anchor)
	restarted.now = f.s.now
	_, err = restarted.Reserve(ctx, "lower", f.user)
	denied(t, err)
	if err = f.s.Admin(ctx, "operator", "grant", f.user, "emergency"); err != nil {
		t.Fatal(err)
	}
	token := f.reserve("emergency")
	f.activate(token, "emergency-handle")
	f.snapshot(stopBytes, 1, "", time.Time{})
	_, err = f.s.Check(ctx, token)
	denied(t, err)
	denied(t, f.s.Admin(ctx, "operator", "grant", f.user, "cannot override stop"))
	if !slices.Contains(f.pending(), "emergency-handle") {
		t.Fatal("missing stop revoke")
	}
}

func TestIntegrationCheckRotationAndRelease(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	token := f.reserve("session")
	deadline := f.activate(token, "first")
	f.now = f.now.Add(20 * time.Second)
	check, err := f.s.Check(ctx, token)
	if err != nil || !check.Equal(deadline) {
		t.Fatal(check, err)
	}
	rotated := f.activate(token, "second")
	if !rotated.Equal(deadline) {
		t.Fatal("rotation renewed authorization")
	}
	if !slices.Contains(f.pending(), "first") {
		t.Fatal("old rotation handle not queued immediately")
	}
	if err = f.s.Revoked(ctx, "first"); err != nil {
		t.Fatal(err)
	}
	renewed, err := f.s.Renew(ctx, token)
	if err != nil || !renewed.Equal(f.now.Add(time.Minute)) {
		t.Fatal(renewed, err)
	}
	if err = f.s.Release(ctx, token); err != nil {
		t.Fatal(err)
	}
	if err = f.s.Release(ctx, token); err != nil {
		t.Fatal("release must be idempotent", err)
	}
	if !slices.Contains(f.pending(), "second") {
		t.Fatal("termination handle not immediately pending")
	}
	_, err = f.s.Renew(ctx, token)
	denied(t, err)
	_, err = f.s.Activate(ctx, token, "after-release")
	denied(t, err)
	if !slices.Contains(f.pending(), "after-release") {
		t.Fatal("late issuance lost")
	}
}

func TestIntegrationOutageFrozenSetAndRecovery(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	token := f.reserve("existing")
	f.activate(token, "existing-handle")
	reserved := f.reserve("in-flight")
	f.now = f.now.Add(10 * time.Second)
	failure := f.now
	f.snapshot(0, 0, "query_failed", failure)
	_, err := f.s.Reserve(ctx, "new", f.user)
	denied(t, err)
	_, err = f.s.Activate(ctx, reserved, "late-outage")
	denied(t, err)
	if !slices.Contains(f.pending(), "late-outage") {
		t.Fatal("in-flight not queued")
	}
	// Continue client renewals, but one success then another failure may not
	// restart the outage clock. Advance less than 60s between client requests.
	for i := range 10 {
		if i > 0 {
			f.now = f.now.Add(29 * time.Second)
		}
		if i == 3 {
			f.snapshot(0, 1, "", time.Time{})
		}
		if i == 4 {
			f.snapshot(0, 0, "query_failed", f.now)
		}
		deadline, err := f.s.Renew(ctx, token)
		if err != nil {
			t.Fatal(err)
		}
		if deadline.After(failure.Add(OutageTTL)) {
			t.Fatal("outage deadline extended")
		}
	}
	f.now = failure.Add(OutageTTL)
	_, err = f.s.Check(ctx, token)
	denied(t, err)
	if !slices.Contains(f.pending(), "existing-handle") {
		t.Fatal("outage expiry not queued")
	}
	// Two trusted samples permit new sessions, never revive the old token.
	f.snapshot(0, 2, "", time.Time{})
	f.reserve("recovered")
	_, err = f.s.Renew(ctx, token)
	denied(t, err)
}

func TestIntegrationEmergencyAdminAndAudit(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	f.snapshot(emergencyBytes, 2, "", time.Time{})
	if err := f.s.Admin(ctx, "operator", "grant", f.user, "first"); err != nil {
		t.Fatal(err)
	}
	entries, err := f.s.List(ctx)
	if err != nil || len(entries) != 1 {
		t.Fatal(entries, err)
	}
	expires := *entries[0].EmergencyExpiresAt
	token := f.reserve("emergency")
	f.activate(token, "emergency")
	f.now = f.now.Add(10 * time.Second)
	if err = f.s.Admin(ctx, "operator", "grant", f.user, "retry"); err != nil {
		t.Fatal(err)
	}
	entries, err = f.s.List(ctx)
	if err != nil || !entries[0].EmergencyExpiresAt.Equal(expires) {
		t.Fatal("retry extended approval", err)
	}
	if err = f.s.Admin(ctx, "operator", "revoke", f.user, "cancel"); err != nil {
		t.Fatal(err)
	}
	_, err = f.s.Check(ctx, token)
	denied(t, err)
	if !slices.Contains(f.pending(), "emergency") {
		t.Fatal("emergency revoke missing")
	}
	if err = f.s.Admin(ctx, "operator", "grant", f.user, "explicit new approval"); err != nil {
		t.Fatal(err)
	}
	entries, err = f.s.List(ctx)
	if err != nil || !entries[0].EmergencyExpiresAt.After(expires) {
		t.Fatal("new approval not allowed", err)
	}
	// Expiry permits a further explicit approval too.
	f.now = *entries[0].EmergencyExpiresAt
	f.snapshot(emergencyBytes, 2, "", time.Time{})
	if err = f.s.Admin(ctx, "operator", "grant", f.user, "after expiry"); err != nil {
		t.Fatal(err)
	}
	var audits int
	if err = f.pool.QueryRow(ctx, `SELECT count(*) FROM relay_budget_audit WHERE actor='operator' AND before_state ? 'user_id' AND after_state ? 'user_id' AND request_id IS NOT NULL`).Scan(&audits); err != nil || audits != 5 {
		t.Fatal(audits, err)
	}
}

func TestIntegrationDeniedUsersAndActiveRemoval(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	unknown, unverified := uuid.NewString(), uuid.NewString()
	f.exec(`INSERT INTO users(id) VALUES ($1::uuid)`, unverified)
	for _, user := range []string{unknown, unverified} {
		denied(t, f.s.Admin(ctx, "operator", "add", user, "denied account"))
		_, err := f.s.Reserve(ctx, "denied", user)
		denied(t, err)
	}
	var deniedAudits int
	if err := f.pool.QueryRow(ctx, `SELECT count(*) FROM relay_budget_audit WHERE result<>'ok'`).Scan(&deniedAudits); err != nil || deniedAudits != 2 {
		t.Fatal(deniedAudits, err)
	}
	token := f.reserve("active")
	f.activate(token, "remove-me")
	// Emergency revoke must leave ordinary sessions alone.
	if err := f.s.Admin(ctx, "operator", "revoke", f.user, "emergency only"); err != nil {
		t.Fatal(err)
	}
	if _, err := f.s.Check(ctx, token); err != nil {
		t.Fatal(err)
	}
	if err := f.s.Admin(ctx, "operator", "remove", f.user, "remove active"); err != nil {
		t.Fatal(err)
	}
	_, err := f.s.Check(ctx, token)
	denied(t, err)
	if !slices.Contains(f.pending(), "remove-me") {
		t.Fatal("active removal not immediately queued")
	}
	if err = f.s.Admin(ctx, "operator", "add", f.user, "re-add"); err != nil {
		t.Fatal(err)
	}
	_, err = f.s.Check(ctx, token)
	denied(t, err)
	token = f.reserve("disable")
	f.activate(token, "disabled")
	f.exec(`UPDATE users SET disabled_at=$2 WHERE id=$1::uuid`, f.user, f.now)
	_, err = f.s.Renew(ctx, token)
	denied(t, err)
	_, err = f.s.Reserve(ctx, "disabled-new", f.user)
	denied(t, err)
}

func TestIntegrationOrphanRetriesAndExpiry(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	if err := f.s.Queue(ctx, "orphan"); err != nil {
		t.Fatal(err)
	}
	if out := f.pending(); !slices.Equal(out, []string{"orphan"}) {
		t.Fatal(out)
	}
	if out := f.pending(); len(out) != 0 {
		t.Fatal("retry not bounded", out)
	}
	f.now = f.now.Add(5 * time.Second)
	// Queue retries must not reset backoff or credential expiry.
	if err := f.s.Queue(ctx, "orphan"); err != nil {
		t.Fatal(err)
	}
	if out := f.pending(); len(out) != 1 {
		t.Fatal("failed revoke lost", out)
	}
	f.now = f.now.Add(10 * time.Second)
	if out := f.pending(); len(out) != 1 {
		t.Fatal("worker crash lost revoke", out)
	}
	if err := f.s.Revoked(ctx, "orphan"); err != nil {
		t.Fatal(err)
	}
	f.now = f.now.Add(time.Minute)
	if out := f.pending(); len(out) != 0 {
		t.Fatal("revoked handle retried", out)
	}
	if err := f.s.Queue(ctx, "expires"); err != nil {
		t.Fatal(err)
	}
	expiry := f.now.Add(CredentialTTL)
	f.now = f.now.Add(9 * time.Minute)
	if err := f.s.Queue(ctx, "expires"); err != nil {
		t.Fatal(err)
	}
	f.now = expiry
	if out := f.pending(); len(out) != 0 {
		t.Fatal("expired orphan retried", out)
	}
}

func TestIntegrationBadStalePeriodAndReservationExpiry(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	reserved := f.reserve("reserved")
	f.now = f.now.Add(AuthorizationTTL)
	_, err := f.s.Activate(ctx, reserved, "too-late")
	denied(t, err)
	f.snapshot(0, 1, "", time.Time{})
	_, err = f.s.Reserve(ctx, "recovering", f.user)
	denied(t, err)
	f.snapshot(0, 2, "", time.Time{})
	start, _ := turnusage.Period(f.s.anchor, f.now)
	f.exec(`UPDATE turn_usage_snapshots SET snapshot='{}'::jsonb WHERE account_id=$1 AND period_start=$2`, f.s.account, start)
	_, err = f.s.Reserve(ctx, "corrupt", f.user)
	denied(t, err)
	f.snapshot(0, 2, "", time.Time{})
	f.now = f.now.Add(90 * time.Second)
	_, err = f.s.Reserve(ctx, "stale", f.user)
	denied(t, err)
	f.snapshot(emergencyBytes, 2, "", time.Time{})
	if err = f.s.Admin(ctx, "operator", "grant", f.user, "this period"); err != nil {
		t.Fatal(err)
	}
	token := f.reserve("old-period")
	f.activate(token, "old-period")
	_, end := turnusage.Period(f.s.anchor, f.now)
	f.now = end.Add(2 * time.Minute)
	_, err = f.s.Reserve(ctx, "unconfirmed", f.user)
	denied(t, err)
	f.snapshot(emergencyBytes, 2, "", time.Time{})
	_, err = f.s.Reserve(ctx, "new-emergency", f.user)
	denied(t, err)
	_, err = f.s.Check(ctx, token)
	denied(t, err)
	if !slices.Contains(f.pending(), "old-period") { // Its credential expired, so no provider work remains.
		var queued bool
		if err = f.pool.QueryRow(ctx, `SELECT queued_at IS NOT NULL FROM relay_budget_credentials WHERE username='old-period'`).Scan(&queued); err != nil || !queued {
			t.Fatal("period did not queue handle", err)
		}
	}
}

func TestIntegrationDatabaseFailureAndAuditAtomicity(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	// A failed audit write must roll back the allowlist mutation too.
	f.exec(`ALTER TABLE relay_budget_audit ADD CONSTRAINT reject_test_actor CHECK (actor<>'fail')`)
	err := f.s.Admin(ctx, "fail", "remove", f.user, "audit must commit")
	if err == nil || errors.Is(err, ErrDenied) {
		t.Fatal("database failure classified as policy", err)
	}
	entries, err := f.s.List(ctx)
	if err != nil || !entries[0].Enabled {
		t.Fatal("unaudited mutation committed", err)
	}
	canceled, cancel := context.WithCancel(ctx)
	cancel()
	_, err = f.s.Reserve(canceled, "db-failure", f.user)
	if err == nil || errors.Is(err, ErrDenied) {
		t.Fatal("database outage admitted or misclassified", err)
	}
	// Simulate an unreadable snapshot table: no fallback authorization.
	f.exec(`ALTER TABLE turn_usage_snapshots RENAME TO hidden_usage`)
	_, err = f.s.Reserve(ctx, "missing-state", f.user)
	if err == nil {
		t.Fatal("missing usage admitted")
	}
}

func TestIntegrationInspectWithoutClaiming(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	token := f.reserve("inspect")
	f.activate(token, "private-handle")
	if err := f.s.Admin(ctx, "operator", "remove", f.user, "close"); err != nil {
		t.Fatal(err)
	}
	events, err := f.s.Audit(ctx)
	if err != nil || len(events) != 2 || events[0].Action != "remove" {
		t.Fatal("missing audit", err)
	}
	if _, err := f.s.Status(ctx); err != nil {
		t.Fatal(err)
	}
	if !slices.Contains(f.pending(), "private-handle") {
		t.Fatal("status claimed a revoke")
	}
}

func TestIntegrationVerifiedAccountsDefaultToRelay(t *testing.T) {
	f := scratch(t)
	ctx := t.Context()
	user := uuid.NewString()
	f.exec(`INSERT INTO users(id,email_verified_at) VALUES ($1::uuid,$2)`, user, f.now)
	token, err := f.s.Reserve(ctx, "fresh", user)
	if err != nil {
		t.Fatal(err)
	}
	f.activate(token, "handle")
	if _, err := f.s.Renew(ctx, token); err != nil {
		t.Fatal(err)
	}
	if err := f.s.Admin(ctx, "admin", "remove", user, "block default"); err != nil {
		t.Fatal(err)
	}
	_, err = f.s.Check(ctx, token)
	denied(t, err)
	_, err = f.s.Reserve(ctx, "blocked", user)
	denied(t, err)
	if err := f.s.Admin(ctx, "admin", "add", user, "unblock"); err != nil {
		t.Fatal(err)
	}
	if _, err = f.s.Reserve(ctx, "restored", user); err != nil {
		t.Fatal(err)
	}
	f.snapshot(emergencyBytes, 2, "", time.Time{})
	other := uuid.NewString()
	f.exec(`INSERT INTO users(id,email_verified_at) VALUES ($1::uuid,$2)`, other, f.now)
	_, err = f.s.Reserve(ctx, "default-emergency", other)
	denied(t, err)
	if err = f.s.Admin(ctx, "admin", "grant", other, "emergency"); err != nil {
		t.Fatal(err)
	}
	if _, err = f.s.Reserve(ctx, "authorized-emergency", other); err != nil {
		t.Fatal(err)
	}
}
