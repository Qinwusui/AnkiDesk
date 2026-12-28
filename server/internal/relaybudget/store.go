package relaybudget

import (
	"context"
	"errors"
	"fmt"
	"strings"
	"time"

	"github.com/google/uuid"
	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

// Store serializes budget decisions and revocation work for a Cloudflare account.
type Store struct {
	pool    *pgxpool.Pool
	account string
	anchor  time.Time
	// Test clock only; production always uses the database clock after locking.
	now func() time.Time
}

// New binds an issuer to the monitor’s account and confirmed monthly UTC anchor.
func New(pool *pgxpool.Pool, accountID string, anchor time.Time) *Store {
	return &Store{pool: pool, account: accountID, anchor: anchor.UTC()}
}

type ledger struct {
	tx              pgx.Tx
	now, start, end time.Time
	high            int64
	outage          *time.Time
	healthy         bool
}

// Policy denials commit reaping and queued handles. Database failures roll back
// and must never be treated as a usable grant by the caller.
func (s *Store) transaction(ctx context.Context, fn func(*ledger) error) error {
	if s.pool == nil || strings.TrimSpace(s.account) == "" || s.anchor.IsZero() {
		return ErrInvalid
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer func() { _ = tx.Rollback(context.Background()) }()
	// This row lock serializes every instance for the same account. The initial
	// timestamps are placeholders; clock and billing period are read AFTER lock.
	_, err = tx.Exec(ctx, `INSERT INTO relay_budget_state(account_id,period_start,period_end)
		VALUES ($1,'1970-01-01 00:00:00+00','1970-01-01 00:00:00+00') ON CONFLICT DO NOTHING`, s.account)
	if err != nil {
		return err
	}
	l := &ledger{tx: tx}
	var oldStart time.Time
	err = tx.QueryRow(ctx, `SELECT period_start,high_water_bytes,outage_since FROM relay_budget_state WHERE account_id=$1 FOR UPDATE`, s.account).Scan(&oldStart, &l.high, &l.outage)
	if err != nil {
		return err
	}
	if err = tx.QueryRow(ctx, `SELECT clock_timestamp()`).Scan(&l.now); err != nil {
		return err
	}
	if s.now != nil {
		l.now = s.now().UTC()
	}
	l.start, l.end = turnusage.Period(s.anchor, l.now)
	if l.start.Before(oldStart) {
		return errors.New("relay billing period moved backwards")
	}
	if !oldStart.Equal(l.start) {
		l.high, l.outage = 0, nil
	}
	snapshot, loadErr := turnusage.Load(ctx, tx, s.account, l.start, l.end)
	if loadErr == nil {
		l.high = max(l.high, snapshot.HighWater)
		l.healthy = snapshot.Report(l.now).State == "healthy"
	}
	if l.healthy {
		l.outage = nil
	} else {
		at := l.now
		if loadErr == nil {
			at = failureStart(snapshot, l.now)
		}
		if l.outage == nil || at.Before(*l.outage) {
			l.outage = &at
		}
	}
	_, err = tx.Exec(ctx, `UPDATE relay_budget_state SET period_start=$2,period_end=$3,high_water_bytes=$4,outage_since=$5 WHERE account_id=$1`, s.account, l.start, l.end, l.high, l.outage)
	if err != nil {
		return err
	}
	if err = s.reap(ctx, l); err != nil {
		return err
	}
	err = fn(l)
	if err != nil && !errors.Is(err, ErrDenied) {
		return err
	}
	if commitErr := tx.Commit(ctx); commitErr != nil {
		return commitErr
	}
	return err
}

// Reap on every operation, including Pending/Check and denied requests. A
// session never survives its last authorization, billing boundary or credential.
func (s *Store) reap(ctx context.Context, l *ledger) error {
	var outageDeadline *time.Time
	if l.outage != nil {
		at := l.outage.Add(OutageTTL)
		outageDeadline = &at
	}
	_, err := l.tx.Exec(ctx, `UPDATE relay_budget_sessions AS r SET closed_at=$2,close_reason='policy'
		WHERE r.account_id=$1 AND r.closed_at IS NULL AND (
		 r.period_start<>$3 OR r.deadline<=$2 OR $4::bigint >= $7::bigint
		 OR NOT EXISTS (SELECT 1 FROM users u WHERE u.id=r.user_id AND u.email_verified_at IS NOT NULL AND u.disabled_at IS NULL)
         OR EXISTS (SELECT 1 FROM relay_budget_allowlist a WHERE a.account_id=r.account_id AND a.user_id=r.user_id AND NOT a.enabled)
		 OR (r.mode='normal' AND $4::bigint >= $8::bigint)
		 OR (r.mode='emergency' AND (r.emergency_expires_at<=$2 OR NOT EXISTS (
		  SELECT 1 FROM relay_budget_allowlist a WHERE a.account_id=r.account_id AND a.user_id=r.user_id
		  AND a.emergency_period_start=$3 AND a.emergency_revoked_at IS NULL AND a.emergency_expires_at>$2)))
		 OR ($5::timestamptz IS NOT NULL AND (r.activated_at IS NULL OR r.activated_at>$5 OR $6::timestamptz<=$2))
		 OR (r.activated_at IS NOT NULL AND NOT EXISTS (SELECT 1 FROM relay_budget_credentials c
		  WHERE c.account_id=r.account_id AND c.username=r.username AND c.token=r.token
		  AND c.queued_at IS NULL AND c.revoked_at IS NULL AND c.expires_at>$2))
		)`, s.account, l.now, l.start, l.high, l.outage, outageDeadline, stopBytes, emergencyBytes)
	if err != nil {
		return err
	}
	_, err = l.tx.Exec(ctx, `UPDATE relay_budget_credentials c SET queued_at=$2,next_attempt_at=$2
		FROM relay_budget_sessions r WHERE c.token=r.token AND c.account_id=$1 AND r.closed_at IS NOT NULL
		AND c.queued_at IS NULL AND c.revoked_at IS NULL`, s.account, l.now)
	return err
}

func readEntry(ctx context.Context, l *ledger, account, user string) (Entry, error) {
	e := Entry{UserID: user, Enabled: true} // No explicit override means eligible for normal relay.
	err := l.tx.QueryRow(ctx, `SELECT enabled,emergency_period_start,emergency_approved_at,emergency_expires_at,emergency_revoked_at
		FROM relay_budget_allowlist WHERE account_id=$1 AND user_id=$2::uuid`, account, user).Scan(&e.Enabled, &e.EmergencyPeriodStart, &e.EmergencyApprovedAt, &e.EmergencyExpiresAt, &e.EmergencyRevokedAt)
	if errors.Is(err, pgx.ErrNoRows) {
		return e, nil
	}
	return e, err
}

func eligibleUser(ctx context.Context, l *ledger, user string) (bool, error) {
	var eligible bool
	err := l.tx.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM users WHERE id=$1::uuid AND email_verified_at IS NOT NULL AND disabled_at IS NULL)`, user).Scan(&eligible)
	return eligible, err
}

// Reserve atomically occupies a relay slot, returning the same token on retry.
func (s *Store) Reserve(ctx context.Context, sid, user string) (string, error) {
	id, err := uuid.Parse(user)
	if err != nil || id == uuid.Nil || strings.TrimSpace(sid) == "" {
		return "", ErrInvalid
	}
	user = id.String()
	var token string
	err = s.transaction(ctx, func(l *ledger) error {
		if !l.healthy || l.high >= stopBytes {
			return ErrDenied
		}
		e, err := readEntry(ctx, l, s.account, user)
		if err != nil {
			return err
		}
		if !e.Enabled {
			return ErrDenied
		}
		eligible, err := eligibleUser(ctx, l, user)
		if err != nil {
			return err
		}
		if !eligible {
			return ErrDenied
		}
		mode, limit := "normal", 2
		var emergency *time.Time
		if l.high >= emergencyBytes {
			if !e.emergency(l.start, l.now) {
				return ErrDenied
			}
			mode, limit, emergency = "emergency", 1, e.EmergencyExpiresAt
		}
		var existingUser string
		err = l.tx.QueryRow(ctx, `SELECT token::text,user_id::text FROM relay_budget_sessions WHERE account_id=$1 AND session_id=$2 AND closed_at IS NULL`, s.account, sid).Scan(&token, &existingUser)
		if err == nil {
			if existingUser != user {
				return ErrDenied
			}
			return nil
		}
		if !errors.Is(err, pgx.ErrNoRows) {
			return err
		}
		var count int
		if err = l.tx.QueryRow(ctx, `SELECT count(*) FROM relay_budget_sessions WHERE account_id=$1 AND user_id=$2::uuid AND closed_at IS NULL`, s.account, user).Scan(&count); err != nil {
			return err
		}
		if count >= limit {
			return ErrDenied
		}
		token = uuid.NewString()
		deadline := earliest(l.now.Add(AuthorizationTTL), l.end)
		if emergency != nil {
			deadline = earliest(deadline, *emergency)
		}
		_, err = l.tx.Exec(ctx, `INSERT INTO relay_budget_sessions(token,account_id,session_id,user_id,period_start,mode,reserved_at,deadline,emergency_expires_at)
			VALUES ($1::uuid,$2,$3,$4::uuid,$5,$6,$7,$8,$9)`, token, s.account, sid, user, l.start, mode, l.now, deadline, emergency)
		return err
	})
	if err != nil {
		return "", err
	}
	return token, nil
}

type session struct {
	activated *time.Time
	deadline  time.Time
	emergency *time.Time
	username  *string
}

func (r session) authorization(l *ledger, credentialExpiry time.Time, renew bool) time.Time {
	deadline := r.deadline
	if renew {
		deadline = l.now.Add(AuthorizationTTL)
	}
	deadline = earliest(deadline, l.end, credentialExpiry)
	if r.emergency != nil {
		deadline = earliest(deadline, *r.emergency)
	}
	if l.outage != nil {
		deadline = earliest(deadline, l.outage.Add(OutageTTL))
	}
	return deadline
}

func (s *Store) active(ctx context.Context, l *ledger, token string) (session, error) {
	var r session
	err := l.tx.QueryRow(ctx, `SELECT activated_at,deadline,emergency_expires_at,username FROM relay_budget_sessions
		WHERE account_id=$1 AND token=$2::uuid AND closed_at IS NULL`, s.account, token).Scan(&r.activated, &r.deadline, &r.emergency, &r.username)
	if errors.Is(err, pgx.ErrNoRows) {
		return r, ErrDenied
	}
	return r, err
}

func validToken(token string) bool { id, err := uuid.Parse(token); return err == nil && id != uuid.Nil }

// Activate also rotates credentials on an active token. Rotation requires
// healthy usage and does not renew the application deadline. On policy denial,
// the newly issued username is committed to the revocation queue.
func (s *Store) Activate(ctx context.Context, token, username string) (time.Time, error) {
	if !validToken(token) || strings.TrimSpace(username) == "" {
		return time.Time{}, ErrInvalid
	}
	var deadline time.Time
	err := s.transaction(ctx, func(l *ledger) error {
		r, err := s.active(ctx, l, token)
		if err != nil && !errors.Is(err, ErrDenied) {
			return err
		}
		if errors.Is(err, ErrDenied) || !l.healthy {
			if err = s.queue(ctx, l, username); err != nil {
				return err
			}
			return ErrDenied
		}
		var owner *string
		var expiry time.Time
		var queued, revoked *time.Time
		err = l.tx.QueryRow(ctx, `SELECT token::text,expires_at,queued_at,revoked_at FROM relay_budget_credentials WHERE account_id=$1 AND username=$2`, s.account, username).Scan(&owner, &expiry, &queued, &revoked)
		if err == nil {
			if owner == nil || *owner != token || queued != nil || revoked != nil || !l.now.Before(expiry) {
				return ErrDenied
			}
		} else if errors.Is(err, pgx.ErrNoRows) {
			expiry = l.now.Add(CredentialTTL)
			_, err = l.tx.Exec(ctx, `INSERT INTO relay_budget_credentials(account_id,username,token,created_at,expires_at,next_attempt_at) VALUES ($1,$2,$3::uuid,$4,$5,$4)`, s.account, username, token, l.now, expiry)
			if err != nil {
				return err
			}
		} else {
			return err
		}
		if r.username != nil && *r.username != username {
			if err = s.queue(ctx, l, *r.username); err != nil {
				return err
			}
		}
		deadline = r.deadline
		if r.activated == nil {
			deadline = earliest(l.now.Add(AuthorizationTTL), l.end)
		}
		deadline = earliest(deadline, expiry)
		if r.emergency != nil {
			deadline = earliest(deadline, *r.emergency)
		}
		_, err = l.tx.Exec(ctx, `UPDATE relay_budget_sessions SET activated_at=coalesce(activated_at,$3),deadline=$4,username=$5 WHERE account_id=$1 AND token=$2::uuid`, s.account, token, l.now, deadline, username)
		return err
	})
	if err != nil {
		return time.Time{}, err
	}
	return deadline, nil
}

// Check applies policy and can shorten the current deadline; it never extends
// it. A denial is an immediate STOP even if an earlier reply had time remaining.
func (s *Store) Check(ctx context.Context, token string) (time.Time, error) {
	return s.authorize(ctx, token, false)
}

// Renew rechecks current policy before extending a live application authorization.
func (s *Store) Renew(ctx context.Context, token string) (time.Time, error) {
	return s.authorize(ctx, token, true)
}

func (s *Store) authorize(ctx context.Context, token string, renew bool) (time.Time, error) {
	if !validToken(token) {
		return time.Time{}, ErrInvalid
	}
	var deadline time.Time
	err := s.transaction(ctx, func(l *ledger) error {
		r, err := s.active(ctx, l, token)
		if err != nil {
			return err
		}
		if r.activated == nil || r.username == nil {
			return ErrDenied
		}
		var expiry time.Time
		if err = l.tx.QueryRow(ctx, `SELECT expires_at FROM relay_budget_credentials WHERE account_id=$1 AND username=$2`, s.account, *r.username).Scan(&expiry); err != nil {
			return err
		}
		deadline = r.authorization(l, expiry, renew)
		if !l.now.Before(deadline) {
			return ErrDenied
		}
		_, err = l.tx.Exec(ctx, `UPDATE relay_budget_sessions SET deadline=$3 WHERE account_id=$1 AND token=$2::uuid`, s.account, token, deadline)
		return err
	})
	if err != nil {
		return time.Time{}, err
	}
	return deadline, nil
}

// Release closes a slot and queues its outstanding credentials in one transaction.
func (s *Store) Release(ctx context.Context, token string) error {
	if !validToken(token) {
		return ErrInvalid
	}
	return s.transaction(ctx, func(l *ledger) error {
		_, err := l.tx.Exec(ctx, `UPDATE relay_budget_sessions SET closed_at=$3,close_reason='released' WHERE account_id=$1 AND token=$2::uuid AND closed_at IS NULL`, s.account, token, l.now)
		if err != nil {
			return err
		}
		return s.reap(ctx, l)
	})
}

func (s *Store) queue(ctx context.Context, l *ledger, username string) error {
	_, err := l.tx.Exec(ctx, `INSERT INTO relay_budget_credentials(account_id,username,created_at,expires_at,queued_at,next_attempt_at)
		VALUES ($1,$2,$3,$4,$3,$3) ON CONFLICT (account_id,username) DO UPDATE
		SET queued_at=coalesce(relay_budget_credentials.queued_at,excluded.queued_at),
		next_attempt_at=CASE WHEN relay_budget_credentials.queued_at IS NULL THEN excluded.next_attempt_at ELSE relay_budget_credentials.next_attempt_at END`, s.account, username, l.now, l.now.Add(CredentialTTL))
	return err
}

// Queue must be retried by the issuer if the database is unavailable after a
// successful Cloudflare call. No local/in-memory fallback can make that durable.
func (s *Store) Queue(ctx context.Context, username string) error {
	if strings.TrimSpace(username) == "" {
		return ErrInvalid
	}
	return s.transaction(ctx, func(l *ledger) error {
		if err := s.queue(ctx, l, username); err != nil {
			return err
		}
		return s.reap(ctx, l)
	})
}

// Pending leases at most 100 due handles. Failed revokes require no ack: they
// retry with 5/10/20/40/60s backoff (at most 20 attempts), until the persisted
// 10m credential expiry. A crashed worker therefore cannot lose a queued revoke.
func (s *Store) Pending(ctx context.Context) ([]string, error) {
	out := []string{}
	err := s.transaction(ctx, func(l *ledger) error {
		rows, err := l.tx.Query(ctx, `WITH due AS (
		 SELECT account_id,username FROM relay_budget_credentials WHERE account_id=$1
		 AND queued_at IS NOT NULL AND revoked_at IS NULL AND expires_at>$2 AND next_attempt_at<=$2 AND attempts<20
		 ORDER BY next_attempt_at,username LIMIT 100
		) UPDATE relay_budget_credentials c SET attempts=c.attempts+1,
		next_attempt_at=$2::timestamptz+make_interval(secs => least(60,5*(1<<least(c.attempts,4))))
		FROM due WHERE c.account_id=due.account_id AND c.username=due.username RETURNING c.username`, s.account, l.now)
		if err != nil {
			return err
		}
		defer rows.Close()
		for rows.Next() {
			var username string
			if err = rows.Scan(&username); err != nil {
				return err
			}
			out = append(out, username)
		}
		return rows.Err()
	})
	if err != nil {
		return nil, err
	}
	return out, nil
}

// Revoked records Cloudflare acknowledgement for a queued username.
func (s *Store) Revoked(ctx context.Context, username string) error {
	if strings.TrimSpace(username) == "" {
		return ErrInvalid
	}
	return s.transaction(ctx, func(l *ledger) error {
		_, err := l.tx.Exec(ctx, `UPDATE relay_budget_credentials SET revoked_at=coalesce(revoked_at,$3) WHERE account_id=$1 AND username=$2 AND queued_at IS NOT NULL`, s.account, username, l.now)
		return err
	})
}

func deny(reason string) error { return fmt.Errorf("%w: %s", ErrDenied, reason) }
