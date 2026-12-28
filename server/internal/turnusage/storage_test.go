package turnusage

import (
	"bytes"
	"context"
	"encoding/json"
	"io"
	"net/http"
	"os"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/store"
	"github.com/jackc/pgx/v5"
)

func TestMonitorConfig(t *testing.T) {
	vars := map[string]string{"ANKIDESK_CF_ACCOUNT_ID": strings.Repeat("a", 32), "ANKIDESK_CF_ANALYTICS_TOKEN": "secret"}
	env := func(k string) string { return vars[k] }
	if _, err := configure("check", env); err != nil {
		t.Fatal(err)
	}
	if _, err := configure("watch", env); err == nil {
		t.Fatal("implicit billing boundary")
	}
	vars["ANKIDESK_CF_BILLING_ANCHOR"] = "2026-12-01T00:00Z"
	if _, err := configure("once", env); err != nil {
		t.Fatal(err)
	}
	vars["ANKIDESK_CF_TURN_API_TOKEN"] = "secret"
	if _, err := configure("watch", env); err == nil || strings.Contains(err.Error(), "secret") {
		t.Fatal("accepted TURN token or leaked secret")
	}
	delete(vars, "ANKIDESK_CF_ANALYTICS_TOKEN")
	if _, err := configure("status", env); err != nil {
		t.Fatal(err)
	}
}

func TestIntegrationTurnUsage(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("requires scratch PostgreSQL")
	}
	ctx := t.Context()
	if _, err := store.Migrate(ctx, url); err != nil {
		t.Fatal(err)
	}
	connect := func() *pgx.Conn {
		c, e := pgx.Connect(ctx, url)
		if e != nil {
			t.Fatal(e)
		}
		t.Cleanup(func() { _ = c.Close(context.Background()) })
		return c
	}
	c, second := connect(), connect()
	if lockCollector(ctx, c) != nil || lockCollector(ctx, second) == nil {
		t.Fatal("advisory lock not exclusive")
	}
	account := strings.Repeat("f", 32)
	now := time.Now().UTC()
	anchor := now.Add(-26 * time.Hour).Truncate(time.Minute)
	start, end := Period(anchor, now)
	if _, err := c.Exec(ctx, `DELETE FROM turn_usage_snapshots WHERE account_id=$1`, account); err != nil {
		t.Fatal(err)
	}
	s, err := Load(ctx, c, account, start, end)
	if err != nil || !s.Polled.IsZero() {
		t.Fatal(s, err)
	}
	if err := s.Poll(ctx, sourceFunc(func(_, _ time.Time) (int64, error) { return 600 * gb, nil }), now, false); err != nil {
		t.Fatal(err)
	}
	if err := save(ctx, c, account, s); err != nil {
		t.Fatal(err)
	}
	s.Observed = 1
	if err := save(ctx, c, account, s); err == nil {
		t.Fatal("corrupt state persisted")
	}
	if err := c.Close(ctx); err != nil {
		t.Fatal(err)
	}
	if lockCollector(ctx, second) != nil {
		t.Fatal("lock not released on exit")
	}
	s, err = Load(ctx, second, account, start, end)
	if err != nil || s.HighWater != 1200*gb || s.Observed != 1200*gb {
		t.Fatal(s, err)
	}
	s.fail(now, "query_failed")
	if err := save(ctx, second, account, s); err != nil {
		t.Fatal(err)
	}
	var out bytes.Buffer
	env := map[string]string{"ANKIDESK_CF_ACCOUNT_ID": account, "ANKIDESK_CF_BILLING_ANCHOR": anchor.Format("2006-01-02T15:04Z"), "ANKIDESK_DATABASE_URL": url}
	if err := Command(ctx, []string{"status"}, func(k string) string { return env[k] }, &out); err != nil {
		t.Fatal(err)
	}
	var r Report
	if json.Unmarshal(out.Bytes(), &r) != nil || r.State != "unavailable" || r.Band != "stop" || r.Enforcing || strings.Contains(out.String(), account) {
		t.Fatal("bad status")
	}
}

func replyWindow(w http.ResponseWriter, r *http.Request, n string) {

	var body struct{ Variables struct{ Start time.Time } }
	if json.NewDecoder(r.Body).Decode(&body) != nil {
		w.WriteHeader(400)
		return
	}
	_, _ = io.WriteString(w, minuteResponse(body.Variables.Start, n))
}
func TestCheckWithoutDatabase(t *testing.T) {
	client := testClient(t, func(w http.ResponseWriter, r *http.Request) { replyWindow(w, r, "837") })
	var out bytes.Buffer
	if err := execute(t.Context(), "check", settings{client: client}, "", &out); err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(out.String(), `"egress_bytes":837`) || strings.Contains(out.String(), testToken) {
		t.Fatal("unexpected check output")
	}
}

func TestIntegrationOnceToStatus(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("requires scratch PostgreSQL")
	}
	ctx := t.Context()
	if _, err := store.Migrate(ctx, url); err != nil {
		t.Fatal(err)
	}
	var bad atomic.Bool
	client := testClient(t, func(w http.ResponseWriter, r *http.Request) {
		if bad.Load() {
			w.WriteHeader(429)
			return
		}
		replyWindow(w, r, "510000000000")
	})
	cfg := settings{account: testAccount, anchor: time.Now().UTC().Add(-26 * time.Hour).Truncate(time.Minute), client: client}
	for _, failing := range []bool{false, true} {
		bad.Store(failing)
		var once, read bytes.Buffer
		if err := execute(ctx, "once", cfg, url, &once); (err != nil) != failing {
			t.Fatal(err)
		}
		if err := execute(ctx, "status", cfg, url, &read); err != nil {
			t.Fatal(err)
		}
		var report Report
		if json.Unmarshal(read.Bytes(), &report) != nil || report.Observed != 1020*gb || report.Band != "emergency" || !report.HasObservation || report.Enforcing || (report.State == "unavailable") != failing || strings.Contains(once.String(), testToken) {
			t.Fatal("invalid observed usage after refresh")
		}
	}
}
