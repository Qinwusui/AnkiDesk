package relaybudget

import (
	"context"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

// Status summarizes the admission inputs without acquiring a slot, updating
// policy, or claiming a queued credential. An issuer may be in direct-only mode.
type Status struct {
	Usage              turnusage.Report `json:"usage"`
	EnabledAccounts    int64            `json:"enabled_accounts"`
	InUse              int64            `json:"unexpired_slots"`
	PendingRevocations int64            `json:"pending_revocations"`
	BudgetHighWater    int64            `json:"budget_high_water_bytes"`
}

// Status does not contact Cloudflare or mutate the ledger.
func (s *Store) Status(ctx context.Context) (Status, error) {
	var result Status
	var now time.Time
	if err := s.pool.QueryRow(ctx, `SELECT clock_timestamp()`).Scan(&now); err != nil {
		return result, err
	}
	start, end := turnusage.Period(s.anchor, now)
	snapshot, err := turnusage.Load(ctx, s.pool, s.account, start, end)
	if err != nil {
		return result, err
	}
	result.Usage = snapshot.Report(now)
	result.Usage.Windows = nil
	err = s.pool.QueryRow(ctx, `SELECT
 (SELECT count(*) FROM users u WHERE u.email_verified_at IS NOT NULL AND u.disabled_at IS NULL AND NOT EXISTS (
  SELECT 1 FROM relay_budget_allowlist a WHERE a.account_id=$1 AND a.user_id=u.id AND NOT a.enabled)),
 (SELECT count(*) FROM relay_budget_sessions WHERE account_id=$1 AND closed_at IS NULL AND deadline>$2),
 (SELECT count(*) FROM relay_budget_credentials WHERE account_id=$1 AND queued_at IS NOT NULL AND revoked_at IS NULL AND expires_at>$2),
 coalesce((SELECT high_water_bytes FROM relay_budget_state WHERE account_id=$1 AND period_start=$3),0)`, s.account, now, start).Scan(&result.EnabledAccounts, &result.InUse, &result.PendingRevocations, &result.BudgetHighWater)
	result.BudgetHighWater = max(snapshot.HighWater, result.BudgetHighWater)
	return result, err
}

// AuditEntry omits credential handles, session IDs and configuration secrets.
type AuditEntry struct {
	RequestID string    `json:"request_id"`
	At        time.Time `json:"created_at"`
	Actor     string    `json:"actor"`
	Action    string    `json:"action"`
	UserID    string    `json:"user_id"`
	Reason    string    `json:"reason"`
	Result    string    `json:"result"`
}

// Audit returns the fifty most recent administrative decisions for the account.
func (s *Store) Audit(ctx context.Context) ([]AuditEntry, error) {
	rows, err := s.pool.Query(ctx, `SELECT request_id::text,created_at,actor,action,user_id::text,reason,result FROM relay_budget_audit WHERE account_id=$1 ORDER BY created_at DESC,id DESC LIMIT 50`, s.account)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	entries := []AuditEntry{}
	for rows.Next() {
		var e AuditEntry
		if err := rows.Scan(&e.RequestID, &e.At, &e.Actor, &e.Action, &e.UserID, &e.Reason, &e.Result); err != nil {
			return nil, err
		}
		entries = append(entries, e)
	}
	return entries, rows.Err()
}
