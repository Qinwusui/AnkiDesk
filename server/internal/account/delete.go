package account

import (
	"context"
	"errors"
	"net/netip"
	"strings"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/captcha"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgtype"
)

// SetOnDeviceDeleted is wired before accepting requests, like device.SetOnChange.
func (s *Service) SetOnDeviceDeleted(fn func(string, string)) { s.onDeviceDeleted = fn }

// RequestDeletion reauthenticates without issuing a session. Deliver a separate
// single-use proof by email; never put it in URLs, analytics, or the dev mail log.
func (s *Service) RequestDeletion(ctx context.Context, address, password, captchaToken string, ip netip.Addr) error {
	email, err := normalizeEmail(address)
	if err != nil || password == "" || len(password) > maxPasswordBytes {
		return ErrInvalidCredentials
	}
	if err = s.limit(ctx, "delete-ip", ip.String(), 30, time.Minute); err != nil {
		return err
	}
	if err = s.limit(ctx, "delete-address", strings.ToLower(email), 5, 15*time.Minute); err != nil {
		return err
	}
	if s.captcha != nil {
		if err = s.captcha.Consume(ctx, captcha.PurposeDeleteAccount, captchaToken); err != nil {
			return ErrCaptchaRequired
		}
	}
	user, err := s.q.GetUserByEmail(ctx, email)
	if err != nil && !errors.Is(err, pgx.ErrNoRows) {
		return err
	}
	hash := s.dummyHash
	if user.PasswordHash != nil {
		hash = *user.PasswordHash
	}
	ok, err := auth.VerifyPassword(hash, password)
	if err != nil {
		return err
	}
	if !ok || user.PasswordHash == nil {
		return ErrInvalidCredentials
	}
	switch s.mail.(type) {
	case nil, mail.LogSender, *mail.LogSender:
		return errors.New("account deletion requires email delivery")
	}
	if err = s.checkMailCooldown(ctx, "delete-cooldown", email); err != nil {
		return err
	}
	token, digest, err := auth.NewOpaqueToken()
	if err != nil {
		return err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer func() { _ = tx.Rollback(ctx) }()
	user, err = lockUser(ctx, tx, user.ID)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && (user.PasswordHash == nil || *user.PasswordHash != hash)) {
		return ErrInvalidCredentials
	}
	if err != nil {
		return err
	}
	_, err = tx.Exec(ctx, `INSERT INTO account_deletion_requests(user_id,token_hash,expires_at) VALUES($1,$2,clock_timestamp()+interval '15 minutes')
     ON CONFLICT(user_id) DO UPDATE SET token_hash=EXCLUDED.token_hash, expires_at=EXCLUDED.expires_at`, user.ID, digest)
	if err != nil {
		return err
	}
	if err = tx.Commit(ctx); err != nil {
		return err
	}
	msg := mail.Message{To: user.Email, Subject: "Confirm permanent deletion of your AnkiDesk account", Body: "Only paste this code on the official AnkiDesk deletion page if you requested permanent deletion. It expires in 15 minutes. Never share it. If this was not you, secure your account immediately.\n\n" + token}
	if user.Locale == "zh-CN" {
		msg.Subject = "确认永久注销 AnkiDesk 账号"
		msg.Body = "仅在你本人要永久删除账号时，将以下注销码粘贴至 AnkiDesk 官网注销页。15 分钟内有效，请勿转发。若非本人操作，请立即保护账号安全。\n\n" + token
	}
	if err = s.mail.Send(ctx, msg); err != nil {
		cleanup, cancel := context.WithTimeout(context.WithoutCancel(ctx), 5*time.Second)
		defer cancel()
		_, _ = s.pool.Exec(cleanup, `DELETE FROM account_deletion_requests WHERE token_hash=$1`, digest)
		return errors.New("account: deletion email delivery failed")
	}
	return nil
}

// ConfirmDeletion holds the parent row until the credentials and all associated
// records are detached or removed. Rollback also restores the single-use proof.
func (s *Service) ConfirmDeletion(ctx context.Context, address, token string, ip netip.Addr) error {
	if err := s.limit(ctx, "confirm-delete", ip.String(), 30, time.Minute); err != nil {
		return err
	}
	email, err := normalizeEmail(address)
	token = strings.TrimSpace(token)
	if err != nil || len(token) != 43 {
		return ErrInvalidCode
	}
	// Reject invalid proofs before taking the budget write barrier.
	var exists bool
	if err = s.pool.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM users u JOIN account_deletion_requests d ON d.user_id=u.id
        WHERE u.email=$1 AND d.token_hash=$2 AND d.expires_at>clock_timestamp())`, email, auth.HashOpaqueToken(token)).Scan(&exists); err != nil {
		return err
	}
	if !exists {
		return ErrInvalidCode
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer func() { _ = tx.Rollback(ctx) }()
	// Budget operations reap this table before reading users or changing handles.
	// Exclude them first, so deletion cannot race late activation or
	// invert their ledger -> user/credential lock order.
	if _, err = tx.Exec(ctx, `LOCK TABLE relay_budget_sessions IN SHARE ROW EXCLUSIVE MODE`); err != nil {
		return err
	}
	var id pgtype.UUID
	err = tx.QueryRow(ctx, `SELECT id FROM users WHERE email=$1 FOR UPDATE`, email).Scan(&id)
	if errors.Is(err, pgx.ErrNoRows) {
		return ErrInvalidCode
	}
	if err != nil {
		return err
	}
	var expires time.Time
	err = tx.QueryRow(ctx, `SELECT expires_at FROM account_deletion_requests
        WHERE user_id=$1 AND token_hash=$2 FOR UPDATE`, id, auth.HashOpaqueToken(token)).Scan(&expires)
	if errors.Is(err, pgx.ErrNoRows) {
		return ErrInvalidCode
	}
	if err != nil {
		return err
	}
	rows, err := tx.Query(ctx, `SELECT id::text FROM devices WHERE user_id=$1 FOR UPDATE`, id)
	if err != nil {
		return err
	}
	deviceIDs, err := pgx.CollectRows(rows, pgx.RowTo[string])
	if err != nil {
		return err
	}
	// Session audit writers hold a session share lock. Wait for them before
	// removing audit rows, and prevent a delayed writer from recreating them.
	rows, err = tx.Query(ctx, `SELECT id FROM connect_sessions WHERE user_id=$1
        OR controller_device_id IN (SELECT id FROM devices WHERE user_id=$1)
        OR host_device_id IN (SELECT id FROM devices WHERE user_id=$1) ORDER BY id FOR UPDATE`, id)
	if err != nil {
		return err
	}
	if _, err = pgx.CollectRows(rows, pgx.RowTo[pgtype.UUID]); err != nil {
		return err
	}
	// now() is fixed at BEGIN; check the wall clock AFTER any lock waits.
	var valid bool
	if err = tx.QueryRow(ctx, `SELECT $1::timestamptz > clock_timestamp()`, expires).Scan(&valid); err != nil {
		return err
	}
	if !valid {
		return ErrInvalidCode
	}
	// Lock the affected relay rows before releasing credential FKs. Other users'
	// sessions to a device owned by this account must also stop.
	for _, stmt := range []string{
		`UPDATE relay_budget_sessions SET closed_at=coalesce(closed_at,now()),close_reason='account_deleted'
        WHERE user_id=$1 OR session_id IN (SELECT id::text FROM connect_sessions WHERE user_id=$1 OR host_device_id IN (SELECT id FROM devices WHERE user_id=$1) OR controller_device_id IN (SELECT id FROM devices WHERE user_id=$1))`,
		`UPDATE relay_budget_credentials c SET token=NULL,queued_at=coalesce(c.queued_at,now()),next_attempt_at=now()
        FROM relay_budget_sessions r WHERE c.token=r.token AND (r.user_id=$1 OR r.session_id IN
        (SELECT id::text FROM connect_sessions WHERE user_id=$1 OR host_device_id IN (SELECT id FROM devices WHERE user_id=$1) OR controller_device_id IN (SELECT id FROM devices WHERE user_id=$1)))`,
		`DELETE FROM relay_budget_sessions WHERE user_id=$1 OR session_id IN
        (SELECT id::text FROM connect_sessions WHERE user_id=$1 OR host_device_id IN (SELECT id FROM devices WHERE user_id=$1)
        OR controller_device_id IN (SELECT id FROM devices WHERE user_id=$1))`,
		`DELETE FROM relay_budget_allowlist WHERE user_id=$1`,
		`DELETE FROM relay_budget_audit WHERE user_id=$1`,
		`DELETE FROM audit_events WHERE user_id=$1 OR device_id IN (SELECT id FROM devices WHERE user_id=$1)
        OR meta->>'host_device_id' IN (SELECT id::text FROM devices WHERE user_id=$1)
        OR meta->>'session_id' IN (SELECT id::text FROM connect_sessions WHERE user_id=$1
        OR host_device_id IN (SELECT id FROM devices WHERE user_id=$1)
        OR controller_device_id IN (SELECT id FROM devices WHERE user_id=$1))`,
		`DELETE FROM users WHERE id=$1`,
	} {
		if _, err = tx.Exec(ctx, stmt, id); err != nil {
			return err
		}
	}
	if err = tx.Commit(ctx); err != nil {
		return err
	}
	cleanup, cancel := context.WithTimeout(context.WithoutCancel(ctx), 5*time.Second)
	defer cancel()
	for _, deviceID := range deviceIDs {
		if s.onDeviceDeleted != nil {
			s.onDeviceDeleted(id.String(), deviceID)
		}
		if s.presence != nil {
			if err = s.presence.MarkOffline(cleanup, deviceID); err != nil {
				s.log.Warn("offline cleanup deferred to presence TTL")
			}
		}
	}
	return nil
}
