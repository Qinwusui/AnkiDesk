package relaybudget

import (
	"context"
	"encoding/json"
	"strings"

	"github.com/google/uuid"
)

// Admin trusts the caller to authenticate the administrator. actor is an audit
// identity (e.g. a local operator), while user must be an internal account UUID.
// Retries of an active approval preserve its original expiry. An explicit grant
// after expiry or revocation creates a new approval; the audit retains both.
func (s *Store) Admin(ctx context.Context, actor, action, user, reason string) error {
	id, err := uuid.Parse(user)
	if err != nil || id == uuid.Nil || strings.TrimSpace(actor) == "" || strings.TrimSpace(reason) == "" {
		return ErrInvalid
	}
	if action != "add" && action != "remove" && action != "grant" && action != "revoke" {
		return ErrInvalid
	}
	user = id.String()
	return s.transaction(ctx, func(l *ledger) error {
		before, err := readEntry(ctx, l, s.account, user)
		if err != nil {
			return err
		}
		var policyErr error
		switch action {
		case "add":
			eligible, checkErr := eligibleUser(ctx, l, user)
			if checkErr != nil {
				return checkErr
			}
			if !eligible {
				policyErr = deny("unknown, unverified or disabled user")
				break
			}
			_, err = l.tx.Exec(ctx, `INSERT INTO relay_budget_allowlist(account_id,user_id) VALUES ($1,$2::uuid)
			 ON CONFLICT (account_id,user_id) DO UPDATE SET enabled=true`, s.account, user)
		case "remove":
			_, err = l.tx.Exec(ctx, `INSERT INTO relay_budget_allowlist (account_id,user_id,enabled,emergency_revoked_at)
             SELECT $1,id,false,$3::timestamptz FROM users WHERE id=$2::uuid
             ON CONFLICT (account_id,user_id) DO UPDATE SET enabled=false,
             emergency_revoked_at=coalesce(relay_budget_allowlist.emergency_revoked_at,excluded.emergency_revoked_at)`, s.account, user, l.now)
		case "revoke":
			_, err = l.tx.Exec(ctx, `UPDATE relay_budget_allowlist SET emergency_revoked_at=coalesce(emergency_revoked_at,$3)
			 WHERE account_id=$1 AND user_id=$2::uuid AND emergency_approved_at IS NOT NULL`, s.account, user, l.now)
		case "grant":
			eligible, checkErr := eligibleUser(ctx, l, user)
			if checkErr != nil {
				return checkErr
			}
			if !eligible || !before.Enabled || !l.healthy || l.high < emergencyBytes || l.high >= stopBytes {
				policyErr = deny("emergency unavailable")
				break
			}
			if before.emergency(l.start, l.now) {
				break
			}
			expires := earliest(l.now.Add(EmergencyTTL), l.end)
			_, err = l.tx.Exec(ctx, `INSERT INTO relay_budget_allowlist(account_id,user_id,enabled,emergency_period_start,emergency_approved_at,emergency_expires_at)
             VALUES ($1,$2::uuid,true,$3,$4,$5) ON CONFLICT (account_id,user_id) DO UPDATE
             SET emergency_period_start=$3,emergency_approved_at=$4,emergency_expires_at=$5,emergency_revoked_at=NULL`, s.account, user, l.start, l.now, expires)
		}
		if err != nil {
			return err
		}
		if err = s.reap(ctx, l); err != nil {
			return err
		}
		after, err := readEntry(ctx, l, s.account, user)
		if err != nil {
			return err
		}
		beforeJSON, err := json.Marshal(before)
		if err != nil {
			return err
		}
		afterJSON, err := json.Marshal(after)
		if err != nil {
			return err
		}
		result := "ok"
		if policyErr != nil {
			result = policyErr.Error()
		}
		_, err = l.tx.Exec(ctx, `INSERT INTO relay_budget_audit(account_id,request_id,actor,action,user_id,reason,result,before_state,after_state,created_at)
		 VALUES ($1,$2::uuid,$3,$4,$5::uuid,$6,$7,$8::jsonb,$9::jsonb,$10)`, s.account, uuid.NewString(), actor, action, user, reason, result, string(beforeJSON), string(afterJSON), l.now)
		if err != nil {
			return err
		}
		return policyErr
	})
}

// List returns explicit account overrides, including emergency expiry.
func (s *Store) List(ctx context.Context) ([]Entry, error) {
	if s.pool == nil || s.account == "" {
		return nil, ErrInvalid
	}
	rows, err := s.pool.Query(ctx, `SELECT user_id::text,enabled,emergency_period_start,emergency_approved_at,emergency_expires_at,emergency_revoked_at
 FROM relay_budget_allowlist WHERE account_id=$1 ORDER BY user_id`, s.account)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := []Entry{}
	for rows.Next() {
		var e Entry
		if err = rows.Scan(&e.UserID, &e.Enabled, &e.EmergencyPeriodStart, &e.EmergencyApprovedAt, &e.EmergencyExpiresAt, &e.EmergencyRevokedAt); err != nil {
			return nil, err
		}
		out = append(out, e)
	}
	return out, rows.Err()
}
