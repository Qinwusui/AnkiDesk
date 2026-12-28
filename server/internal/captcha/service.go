package captcha

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"net/netip"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
)

const (
	// PurposeRegister binds a captcha pass token to account registration.
	PurposeRegister = "register"
	// PurposeDeleteAccount binds a captcha pass token to account deletion requests.
	PurposeDeleteAccount = "delete_account"

	// ChallengeTTL is the lifetime of an issued slider puzzle challenge.
	ChallengeTTL = 2 * time.Minute
	// PassTTL is the lifetime of a verified single-use pass token.
	PassTTL = 3 * time.Minute

	// TolerancePx is the allowed absolute horizontal gap tolerance.
	TolerancePx = 6
	// MinDurationMs rejects impossibly fast automated drags.
	MinDurationMs = 180
	// MaxDurationMs rejects stale/automated drags.
	MaxDurationMs = 30000
	// MinTrailPoints requires multiple pointer samples.
	MinTrailPoints = 5
	// MaxTrailPoints caps payload sample count.
	MaxTrailPoints = 240

	issueLimitPerMin  = 30
	verifyLimitPerMin = 30
)

var (
	// ErrInvalidPurpose is returned for unsupported challenge purposes.
	ErrInvalidPurpose = errors.New("captcha: invalid purpose")
	// ErrFailed is returned when a slider verification attempt fails.
	ErrFailed = errors.New("captcha: verification failed")
	// ErrRequired is returned when a pass token is missing, invalid, expired, or mismatched.
	ErrRequired = errors.New("captcha: human verification required")
)

// RateLimitError reports an exceeded captcha endpoint rate limit window.
type RateLimitError struct {
	RetryAfter time.Duration
}

func (e *RateLimitError) Error() string { return "captcha: too many attempts" }

// Challenge is the public payload sent to clients.
type Challenge struct {
	ChallengeID string `json:"challenge_id"`
	Width       int    `json:"width"`
	Height      int    `json:"height"`
	PieceSize   int    `json:"piece_size"`
	Y           int    `json:"y"`
	BgPNG       string `json:"bg_png"`
	PiecePNG    string `json:"piece_png"`
	ExpiresIn   int    `json:"expires_in"`
}

// VerifyInput carries a client's slider puzzle solution and drag trajectory.
type VerifyInput struct {
	ChallengeID string   `json:"challenge_id"`
	X           int      `json:"x"`
	DurationMs  int64    `json:"duration_ms"`
	Trail       [][3]int `json:"trail"`
}

// Pass is returned after a successful slider verification.
type Pass struct {
	CaptchaToken string `json:"captcha_token"`
	ExpiresIn    int    `json:"expires_in"`
}

// Verifier consumes a single-use pass token for an expected purpose.
type Verifier interface {
	Consume(ctx context.Context, purpose, token string) error
}

// Service issues and verifies self-hosted slider puzzle CAPTCHAs.
type Service struct {
	store   Store
	limiter ratelimit.Limiter
	now     func() time.Time
}

// NewService constructs a slider CAPTCHA service.
func NewService(store Store, limiter ratelimit.Limiter) *Service {
	return &Service{
		store:   store,
		limiter: limiter,
		now:     time.Now,
	}
}

// ValidPurpose reports whether purpose is allowed.
func ValidPurpose(purpose string) bool {
	return purpose == PurposeRegister || purpose == PurposeDeleteAccount
}

// Issue generates and stores a new single-use slider puzzle challenge.
func (s *Service) Issue(ctx context.Context, purpose string, ip netip.Addr) (Challenge, error) {
	if !ValidPurpose(purpose) {
		return Challenge{}, ErrInvalidPurpose
	}
	if err := s.limit(ctx, "captcha-issue", ip.String(), issueLimitPerMin, time.Minute); err != nil {
		return Challenge{}, err
	}
	puzzle, err := generatePuzzle()
	if err != nil {
		return Challenge{}, err
	}
	id, err := randomToken(18)
	if err != nil {
		return Challenge{}, err
	}
	rec := ChallengeRecord{
		Purpose:   purpose,
		TargetX:   puzzle.targetX,
		CreatedAt: s.now().UnixMilli(),
	}
	if err := s.store.SaveChallenge(ctx, id, rec, ChallengeTTL); err != nil {
		return Challenge{}, err
	}
	return Challenge{
		ChallengeID: id,
		Width:       Width,
		Height:      Height,
		PieceSize:   PieceSize,
		Y:           puzzle.targetY,
		BgPNG:       puzzle.bgPNG,
		PiecePNG:    puzzle.piecePNG,
		ExpiresIn:   int(ChallengeTTL / time.Second),
	}, nil
}

// Verify consumes a challenge and issues a single-use pass token on valid drag.
func (s *Service) Verify(ctx context.Context, in VerifyInput, ip netip.Addr) (Pass, error) {
	if err := s.limit(ctx, "captcha-verify", ip.String(), verifyLimitPerMin, time.Minute); err != nil {
		return Pass{}, err
	}
	if in.ChallengeID == "" || len(in.ChallengeID) > 64 {
		return Pass{}, ErrFailed
	}
	rec, ok, err := s.store.PopChallenge(ctx, in.ChallengeID)
	if err != nil {
		return Pass{}, err
	}
	if !ok || !ValidPurpose(rec.Purpose) {
		return Pass{}, ErrFailed
	}
	elapsed := s.now().UnixMilli() - rec.CreatedAt
	if elapsed < MinDurationMs || elapsed > ChallengeTTL.Milliseconds() {
		return Pass{}, ErrFailed
	}
	diff := in.X - rec.TargetX
	if diff < -TolerancePx || diff > TolerancePx {
		return Pass{}, ErrFailed
	}
	if !validTrail(in.X, in.DurationMs, in.Trail) {
		return Pass{}, ErrFailed
	}
	token, err := randomToken(32)
	if err != nil {
		return Pass{}, err
	}
	if err := s.store.SavePass(ctx, hashToken(token), rec.Purpose, PassTTL); err != nil {
		return Pass{}, err
	}
	return Pass{
		CaptchaToken: token,
		ExpiresIn:    int(PassTTL / time.Second),
	}, nil
}

// Consume atomically validates and invalidates a single-use pass token.
func (s *Service) Consume(ctx context.Context, purpose, token string) error {
	if !ValidPurpose(purpose) || len(token) < 16 || len(token) > 128 {
		return ErrRequired
	}
	storedPurpose, ok, err := s.store.PopPass(ctx, hashToken(token))
	if err != nil {
		return err
	}
	if !ok || storedPurpose != purpose {
		return ErrRequired
	}
	return nil
}

func (s *Service) limit(ctx context.Context, scope, subject string, maxCount int, window time.Duration) error {
	if s.limiter == nil {
		return nil
	}
	dec, err := s.limiter.Allow(ctx, scope+":"+subject, maxCount, window)
	if err != nil {
		return err
	}
	if !dec.Allowed {
		return &RateLimitError{RetryAfter: dec.RetryAfter}
	}
	return nil
}

func validTrail(x int, durationMs int64, trail [][3]int) bool {
	if durationMs < MinDurationMs || durationMs > MaxDurationMs {
		return false
	}
	n := len(trail)
	if n < MinTrailPoints || n > MaxTrailPoints {
		return false
	}
	if trail[0][0] < -12 || trail[0][0] > 12 || trail[0][2] < 0 {
		return false
	}
	last := trail[n-1]
	dxEnd := last[0] - x
	if dxEnd < -8 || dxEnd > 8 || last[2] < 100 || int64(last[2]) > MaxDurationMs {
		return false
	}
	for i := 1; i < n; i++ {
		if trail[i][2] < trail[i-1][2] {
			return false
		}
		if trail[i][0] < -20 || trail[i][0] > Width+20 {
			return false
		}
	}
	// Reject perfectly constant-step synthetic linear ramps (constant Δdx AND constant Δdt).
	if n >= 6 {
		dxStep := trail[1][0] - trail[0][0]
		dtStep := trail[1][2] - trail[0][2]
		uniform := true
		for i := 2; i < n; i++ {
			if trail[i][0]-trail[i-1][0] != dxStep || trail[i][2]-trail[i-1][2] != dtStep {
				uniform = false
				break
			}
		}
		if uniform {
			return false
		}
	}
	return true
}

func randomToken(numBytes int) (string, error) {
	buf := make([]byte, numBytes)
	if _, err := rand.Read(buf); err != nil {
		return "", fmt.Errorf("captcha: rand: %w", err)
	}
	return base64.RawURLEncoding.EncodeToString(buf), nil
}

func hashToken(token string) string {
	sum := sha256.Sum256([]byte(token))
	return hex.EncodeToString(sum[:])
}
