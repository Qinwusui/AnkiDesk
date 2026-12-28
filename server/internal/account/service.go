// Package account implements sign-up, email verification, sign-in, and token lifecycle.
package account

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net/netip"
	"strings"
	"time"

	"github.com/google/uuid"
	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgtype"
	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/captcha"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/presence"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/Qinwusui/AnkiDesk/server/internal/store/db"
)

const (
	purposeVerifyEmail = "verify_email"
	codeTTL            = 15 * time.Minute
	codeCooldown       = 60 * time.Second
	refreshTTL         = 60 * 24 * time.Hour

	registerLimit = 5
	verifyLimit   = 10
	loginLimit    = 10
	refreshLimit  = 30

	uniqueViolation = "23505"
)

// Service sentinel errors mapped by the HTTP layer.
var (
	ErrInvalidCredentials     = errors.New("account: invalid email or password")
	ErrEmailNotVerified       = errors.New("account: email address is not verified")
	ErrEmailAlreadyRegistered = errors.New("account: email address is already registered")
	ErrCaptchaRequired        = errors.New("account: human verification is required")
	ErrInvalidCode            = errors.New("account: invalid or expired code")
	ErrInvalidToken           = errors.New("account: invalid or expired token")
)

// InputError reports a field-level validation failure.
type InputError struct {
	Field   string
	Message string
}

func (e *InputError) Error() string { return "account: " + e.Field + ": " + e.Message }

// RateLimitError reports an exceeded rate limit window.
type RateLimitError struct {
	RetryAfter time.Duration
}

func (e *RateLimitError) Error() string { return "account: too many attempts" }

// User is the authenticated account summary.
type User struct {
	ID            string
	Email         string
	EmailVerified bool
	Locale        string
}

// Tokens bundles an access token, refresh token, and authenticated user.
type Tokens struct {
	AccessToken  string
	ExpiresIn    time.Duration
	RefreshToken string
	User         User
}

// RegisterInput carries sign-up fields and client IP.
type RegisterInput struct {
	Email        string
	Password     string
	Locale       string
	CaptchaToken string
	IP           netip.Addr
}

// Config configures an account Service.
type Config struct {
	Pool     *pgxpool.Pool
	Hasher   auth.PasswordHasher
	Tokens   *auth.TokenManager
	Mail     mail.Sender
	Limiter  ratelimit.Limiter
	Captcha  captcha.Verifier
	Presence presence.Store
	Logger   *slog.Logger
}

// Service manages registration, verification, sign-in, and token rotation.
type Service struct {
	pool            *pgxpool.Pool
	q               *db.Queries
	hasher          auth.PasswordHasher
	tokens          *auth.TokenManager
	mail            mail.Sender
	limiter         ratelimit.Limiter
	captcha         captcha.Verifier
	presence        presence.Store
	log             *slog.Logger
	dummyHash       string
	onDeviceDeleted func(string, string)
}

// New constructs a Service with a precomputed dummy Argon2id hash for timing parity.
func New(cfg Config) (*Service, error) {
	unguessable, _, err := auth.NewOpaqueToken()
	if err != nil {
		return nil, err
	}
	dummy, err := cfg.Hasher.Hash(unguessable)
	if err != nil {
		return nil, err
	}
	logger := cfg.Logger
	if logger == nil {
		logger = slog.Default()
	}
	return &Service{
		pool:      cfg.Pool,
		q:         db.New(cfg.Pool),
		hasher:    cfg.Hasher,
		tokens:    cfg.Tokens,
		mail:      cfg.Mail,
		limiter:   cfg.Limiter,
		captcha:   cfg.Captcha,
		presence:  cfg.Presence,
		log:       logger,
		dummyHash: dummy,
	}, nil
}

// Register creates or refreshes an unverified account and sends a 6-digit verification code.
// Already-verified accounts return ErrEmailAlreadyRegistered.
func (s *Service) Register(ctx context.Context, in RegisterInput) error {
	email, err := normalizeEmail(in.Email)
	if err != nil {
		return err
	}
	if err := validatePassword(in.Password); err != nil {
		return err
	}
	if err := s.limit(ctx, "register", in.IP.String(), registerLimit, time.Hour); err != nil {
		return err
	}
	if s.captcha != nil {
		if err := s.captcha.Consume(ctx, captcha.PurposeRegister, in.CaptchaToken); err != nil {
			return ErrCaptchaRequired
		}
	}
	// Count every registration before lookup, including verified/nonexistent
	// addresses. Login resends share this budget across IPs and email casing.
	if err := s.limitVerificationMail(ctx, email); err != nil {
		return err
	}
	hash, err := s.hasher.Hash(in.Password)
	if err != nil {
		return err
	}

	user, err := s.q.GetUserByEmail(ctx, email)
	switch {
	case errors.Is(err, pgx.ErrNoRows):
		if err := s.checkMailCooldown(ctx, "verify-cooldown", email); err != nil {
			return err
		}
		user, err = s.q.CreateUser(ctx, db.CreateUserParams{Email: email, PasswordHash: &hash, Locale: normalizeLocale(in.Locale)})
		if isUniqueViolation(err) {
			if existing, existingErr := s.q.GetUserByEmail(ctx, email); existingErr == nil && existing.EmailVerifiedAt.Valid {
				return ErrEmailAlreadyRegistered
			}
			return nil
		}
		if err != nil {
			return fmt.Errorf("account: creating user: %w", err)
		}
		s.audit(ctx, user.ID, pgtype.UUID{}, "register", in.IP)
	case err != nil:
		return fmt.Errorf("account: loading user: %w", err)
	case user.EmailVerifiedAt.Valid:
		s.audit(ctx, user.ID, pgtype.UUID{}, "register_existing_account", in.IP)
		return ErrEmailAlreadyRegistered
	default:
		if err := s.checkMailCooldown(ctx, "verify-cooldown", email); err != nil {
			return err
		}
		if err := s.q.SetUserPassword(ctx, db.SetUserPasswordParams{ID: user.ID, PasswordHash: &hash}); err != nil {
			return fmt.Errorf("account: updating password: %w", err)
		}
	}
	return s.sendVerificationCode(ctx, user)
}

// VerifyEmail consumes the 6-digit code, marks the address verified, and signs the user in.
func (s *Service) VerifyEmail(ctx context.Context, emailIn, code string, ip netip.Addr) (Tokens, error) {
	email, err := normalizeEmail(emailIn)
	if err != nil {
		return Tokens{}, ErrInvalidCode
	}
	if err := s.limit(ctx, "verify-ip", ip.String(), verifyLimit, codeTTL); err != nil {
		return Tokens{}, err
	}
	// Keep the existing address budget independent of issued tokens: resending
	// or changing IP must never reset the six-digit guessing allowance.
	if err := s.limit(ctx, "verify", strings.ToLower(email), verifyLimit, codeTTL); err != nil {
		return Tokens{}, err
	}
	code = strings.TrimSpace(code)
	if len(code) != 6 || strings.IndexFunc(code, func(r rune) bool { return r < '0' || r > '9' }) >= 0 {
		return Tokens{}, ErrInvalidCode
	}
	user, err := s.q.GetUserByEmail(ctx, email)
	if errors.Is(err, pgx.ErrNoRows) {
		return Tokens{}, ErrInvalidCode
	}
	if err != nil {
		return Tokens{}, fmt.Errorf("account: loading user: %w", err)
	}
	if user.DisabledAt.Valid {
		return Tokens{}, ErrInvalidCode
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return Tokens{}, fmt.Errorf("account: starting transaction: %w", err)
	}
	defer func() { _ = tx.Rollback(ctx) }()
	q := s.q.WithTx(tx)
	user, err = lockUser(ctx, tx, user.ID)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && user.DisabledAt.Valid) {
		return Tokens{}, ErrInvalidCode
	}
	if err != nil {
		return Tokens{}, err
	}

	_, err = q.ConsumeEmailToken(ctx, db.ConsumeEmailTokenParams{
		TokenHash: codeHash(user.ID, purposeVerifyEmail, code),
		Purpose:   purposeVerifyEmail,
	})
	if errors.Is(err, pgx.ErrNoRows) {
		return Tokens{}, ErrInvalidCode
	}
	if err != nil {
		return Tokens{}, fmt.Errorf("account: consuming code: %w", err)
	}
	if err := q.MarkEmailVerified(ctx, user.ID); err != nil {
		return Tokens{}, fmt.Errorf("account: marking email verified: %w", err)
	}
	user.EmailVerifiedAt = pgtype.Timestamptz{Time: time.Now(), Valid: true}

	familyID, err := newUUID()
	if err != nil {
		return Tokens{}, err
	}
	tokens, err := s.newSession(ctx, q, user, familyID, pgtype.UUID{})
	if err != nil {
		return Tokens{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return Tokens{}, fmt.Errorf("account: committing: %w", err)
	}
	s.audit(ctx, user.ID, pgtype.UUID{}, "email_verified", ip)
	return tokens, nil
}

// Login authenticates an email/password pair and issues a new token family.
func (s *Service) Login(ctx context.Context, emailIn, password string, ip netip.Addr) (Tokens, error) {
	email, err := normalizeEmail(emailIn)
	if err != nil {
		return Tokens{}, ErrInvalidCredentials
	}
	if err := s.limit(ctx, "login", strings.ToLower(email)+"|"+ip.String(), loginLimit, time.Minute); err != nil {
		return Tokens{}, err
	}
	user, err := s.q.GetUserByEmail(ctx, email)
	if err != nil && !errors.Is(err, pgx.ErrNoRows) {
		return Tokens{}, fmt.Errorf("account: loading user: %w", err)
	}
	hasPassword := err == nil && user.PasswordHash != nil
	hash := s.dummyHash
	if hasPassword {
		hash = *user.PasswordHash
	}
	matches, err := auth.VerifyPassword(hash, password)
	if err != nil {
		return Tokens{}, fmt.Errorf("account: verifying password: %w", err)
	}
	if !hasPassword || !matches || user.DisabledAt.Valid {
		s.audit(ctx, user.ID, pgtype.UUID{}, "login_failed", ip)
		return Tokens{}, ErrInvalidCredentials
	}
	if !user.EmailVerifiedAt.Valid {
		sendErr := s.checkMailCooldown(ctx, "verify-cooldown", email)
		if sendErr == nil {
			sendErr = s.limitVerificationMail(ctx, email)
		}
		if sendErr == nil {
			sendErr = s.sendVerificationCode(ctx, user)
		}
		var limited *RateLimitError
		if sendErr != nil && !errors.As(sendErr, &limited) {
			// SMTP errors may include recipient addresses or message contents.
			s.log.WarnContext(ctx, "failed to resend verification email")
		}
		return Tokens{}, ErrEmailNotVerified
	}
	familyID, err := newUUID()
	if err != nil {
		return Tokens{}, err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return Tokens{}, err
	}
	defer func() { _ = tx.Rollback(ctx) }()
	user, err = lockUser(ctx, tx, user.ID)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && (user.DisabledAt.Valid || user.PasswordHash == nil || *user.PasswordHash != hash)) {
		return Tokens{}, ErrInvalidCredentials
	}
	if err != nil {
		return Tokens{}, err
	}
	tokens, err := s.newSession(ctx, s.q.WithTx(tx), user, familyID, pgtype.UUID{})
	if err != nil {
		return Tokens{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return Tokens{}, err
	}
	s.audit(ctx, user.ID, pgtype.UUID{}, "login", ip)
	return tokens, nil
}

// Refresh rotates a single-use refresh token. Reusing a rotated token revokes its whole family.
func (s *Service) Refresh(ctx context.Context, refreshToken string, ip netip.Addr) (Tokens, error) {
	if strings.TrimSpace(refreshToken) == "" {
		return Tokens{}, ErrInvalidToken
	}
	if err := s.limit(ctx, "refresh", ip.String(), refreshLimit, time.Minute); err != nil {
		return Tokens{}, err
	}
	current, err := s.q.GetRefreshTokenByHash(ctx, auth.HashOpaqueToken(refreshToken))
	if errors.Is(err, pgx.ErrNoRows) {
		return Tokens{}, ErrInvalidToken
	}
	if err != nil {
		return Tokens{}, fmt.Errorf("account: loading refresh token: %w", err)
	}
	if current.RevokedAt.Valid || !current.ExpiresAt.Time.After(time.Now()) {
		return Tokens{}, ErrInvalidToken
	}
	if current.RotatedAt.Valid {
		return Tokens{}, s.revokeReusedFamily(ctx, current, ip)
	}
	user, err := s.q.GetUserByID(ctx, current.UserID)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && user.DisabledAt.Valid) {
		return Tokens{}, ErrInvalidToken
	}
	if err != nil {
		return Tokens{}, fmt.Errorf("account: loading user: %w", err)
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return Tokens{}, fmt.Errorf("account: starting transaction: %w", err)
	}
	defer func() { _ = tx.Rollback(ctx) }()
	q := s.q.WithTx(tx)
	user, err = lockUser(ctx, tx, current.UserID)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && user.DisabledAt.Valid) {
		return Tokens{}, ErrInvalidToken
	}
	if err != nil {
		return Tokens{}, err
	}

	rotated, err := q.MarkRefreshTokenRotated(ctx, current.ID)
	if err != nil {
		return Tokens{}, fmt.Errorf("account: rotating refresh token: %w", err)
	}
	if rotated == 0 {
		if err := tx.Rollback(ctx); err != nil {
			return Tokens{}, err
		}
		return Tokens{}, s.revokeReusedFamily(ctx, current, ip)
	}
	tokens, err := s.newSession(ctx, q, user, current.FamilyID, current.DeviceID)
	if err != nil {
		return Tokens{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return Tokens{}, fmt.Errorf("account: committing: %w", err)
	}
	return tokens, nil
}

// Logout revokes the token family and marks any bound device offline immediately.
func (s *Service) Logout(ctx context.Context, refreshToken string) error {
	if strings.TrimSpace(refreshToken) == "" {
		return nil
	}
	current, err := s.q.GetRefreshTokenByHash(ctx, auth.HashOpaqueToken(refreshToken))
	if errors.Is(err, pgx.ErrNoRows) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("account: loading refresh token: %w", err)
	}
	if _, err := s.q.RevokeRefreshTokenFamily(ctx, current.FamilyID); err != nil {
		return fmt.Errorf("account: revoking tokens: %w", err)
	}
	if current.DeviceID.Valid && s.presence != nil {
		if err := s.presence.MarkOffline(ctx, current.DeviceID.String()); err != nil {
			s.log.WarnContext(ctx, "marking device offline on logout failed", "device_id", current.DeviceID.String(), "err", err)
		}
	}
	s.audit(ctx, current.UserID, current.DeviceID, "logout", netip.Addr{})
	return nil
}

// Authenticate verifies a bearer access token and checks the user's current status.
func (s *Service) Authenticate(ctx context.Context, accessToken string) (User, error) {
	claims, err := s.tokens.Verify(accessToken)
	if err != nil {
		return User{}, ErrInvalidToken
	}
	var id pgtype.UUID
	if err := id.Scan(claims.UserID); err != nil {
		return User{}, ErrInvalidToken
	}
	user, err := s.q.GetUserByID(ctx, id)
	if errors.Is(err, pgx.ErrNoRows) {
		return User{}, ErrInvalidToken
	}
	if err != nil {
		return User{}, fmt.Errorf("account: loading user: %w", err)
	}
	if user.DisabledAt.Valid || user.TokenVersion != claims.TokenVersion {
		return User{}, ErrInvalidToken
	}
	return toPublicUser(user), nil
}

func (s *Service) checkMailCooldown(ctx context.Context, scope, email string) error {
	return s.limit(ctx, scope, strings.ToLower(email), 1, codeCooldown)
}

// This counter is deliberately separate from verification attempts. Neither
// issuing a new code nor failed delivery refunds or resets either budget.
func (s *Service) limitVerificationMail(ctx context.Context, email string) error {
	return s.limit(ctx, "verification-mail", strings.ToLower(email), registerLimit, time.Hour)
}

func (s *Service) sendVerificationCode(ctx context.Context, user db.User) error {
	code, err := auth.NewVerificationCode()
	if err != nil {
		return err
	}
	if err := s.q.DeleteEmailTokensByPurpose(ctx, db.DeleteEmailTokensByPurposeParams{
		UserID:  user.ID,
		Purpose: purposeVerifyEmail,
	}); err != nil {
		return fmt.Errorf("account: removing old codes: %w", err)
	}
	_, err = s.q.CreateEmailToken(ctx, db.CreateEmailTokenParams{
		UserID:    user.ID,
		Purpose:   purposeVerifyEmail,
		TokenHash: codeHash(user.ID, purposeVerifyEmail, code),
		ExpiresAt: pgtype.Timestamptz{Time: time.Now().Add(codeTTL), Valid: true},
	})
	if err != nil {
		return fmt.Errorf("account: storing code: %w", err)
	}
	if err := s.mail.Send(ctx, verificationMail(user.Email, user.Locale, code)); err != nil {
		return errors.New("account: sending verification mail failed")
	}
	return nil
}

func verificationMail(to, locale, code string) mail.Message {
	if locale == "zh-CN" {
		return mail.Message{
			To:      to,
			Subject: "AnkiDesk 验证码",
			Body:    "你的 AnkiDesk 验证码是 " + code + "，15 分钟内有效。如果这不是你本人的操作，请忽略这封邮件。",
		}
	}
	return mail.Message{
		To:      to,
		Subject: "Your AnkiDesk verification code",
		Body:    "Your AnkiDesk verification code is " + code + ". It expires in 15 minutes. If you did not request it, ignore this mail.",
	}
}

// lockUser serializes session issuance with account deletion. Always acquire
// this parent lock before touching email or refresh-token rows.
func lockUser(ctx context.Context, tx pgx.Tx, id pgtype.UUID) (db.User, error) {
	if err := tx.QueryRow(ctx, `SELECT id FROM users WHERE id=$1 FOR UPDATE`, id).Scan(&id); err != nil {
		return db.User{}, err
	}
	return db.New(tx).GetUserByID(ctx, id)
}

func (s *Service) newSession(ctx context.Context, q *db.Queries, user db.User, familyID, deviceID pgtype.UUID) (Tokens, error) {
	refresh, hash, err := auth.NewOpaqueToken()
	if err != nil {
		return Tokens{}, err
	}
	_, err = q.CreateRefreshToken(ctx, db.CreateRefreshTokenParams{
		UserID:    user.ID,
		DeviceID:  deviceID,
		FamilyID:  familyID,
		TokenHash: hash,
		ExpiresAt: pgtype.Timestamptz{Time: time.Now().Add(refreshTTL), Valid: true},
	})
	if err != nil {
		return Tokens{}, fmt.Errorf("account: storing refresh token: %w", err)
	}
	access, ttl, err := s.tokens.Issue(auth.AccessClaims{UserID: user.ID.String(), TokenVersion: user.TokenVersion})
	if err != nil {
		return Tokens{}, err
	}
	return Tokens{
		AccessToken:  access,
		ExpiresIn:    ttl,
		RefreshToken: refresh,
		User:         toPublicUser(user),
	}, nil
}

func (s *Service) revokeReusedFamily(ctx context.Context, token db.RefreshToken, ip netip.Addr) error {
	if _, err := s.q.RevokeRefreshTokenFamily(ctx, token.FamilyID); err != nil {
		return fmt.Errorf("account: revoking tokens: %w", err)
	}
	if token.DeviceID.Valid && s.presence != nil {
		_ = s.presence.MarkOffline(ctx, token.DeviceID.String())
	}
	s.audit(ctx, token.UserID, token.DeviceID, "refresh_token_reuse", ip)
	return ErrInvalidToken
}

func (s *Service) limit(ctx context.Context, scope, id string, allowed int, window time.Duration) error {
	sum := sha256.Sum256([]byte(id))
	decision, err := s.limiter.Allow(ctx, scope+":"+hex.EncodeToString(sum[:16]), allowed, window)
	if err != nil {
		return fmt.Errorf("account: rate limiter: %w", err)
	}
	if !decision.Allowed {
		return &RateLimitError{RetryAfter: decision.RetryAfter}
	}
	return nil
}

func (s *Service) audit(ctx context.Context, userID, deviceID pgtype.UUID, event string, ip netip.Addr) {
	params := db.CreateAuditEventParams{UserID: userID, DeviceID: deviceID, Type: event, Meta: json.RawMessage("{}")}
	if ip.IsValid() {
		params.Ip = &ip
	}
	if err := s.q.CreateAuditEvent(ctx, params); err != nil {
		s.log.ErrorContext(ctx, "writing audit event failed", "type", event, "err", err)
	}
}

func toPublicUser(u db.User) User {
	return User{ID: u.ID.String(), Email: u.Email, EmailVerified: u.EmailVerifiedAt.Valid, Locale: u.Locale}
}

func codeHash(userID pgtype.UUID, purpose, code string) []byte {
	h := sha256.New()
	h.Write(userID.Bytes[:])
	h.Write([]byte{0})
	h.Write([]byte(purpose))
	h.Write([]byte{0})
	h.Write([]byte(code))
	return h.Sum(nil)
}

func newUUID() (pgtype.UUID, error) {
	id, err := uuid.NewV7()
	if err != nil {
		return pgtype.UUID{}, fmt.Errorf("account: generating uuid: %w", err)
	}
	return pgtype.UUID{Bytes: id, Valid: true}, nil
}

func isUniqueViolation(err error) bool {
	var pgErr *pgconn.PgError
	return errors.As(err, &pgErr) && pgErr.Code == uniqueViolation
}
