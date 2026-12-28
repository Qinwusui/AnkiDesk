package captcha

import (
	"bytes"
	"context"
	"encoding/base64"
	"errors"
	"image/png"
	"net/netip"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
)

func humanTrail(targetX int) [][3]int {
	// Variable step sizes and variable timing mimicking a human ease-out drag.
	fracs := []float64{0.0, 0.08, 0.24, 0.45, 0.67, 0.84, 0.94, 0.99, 1.0}
	dts := []int{0, 28, 65, 112, 168, 229, 298, 370, 445}
	dys := []int{0, 1, 2, 1, -1, 0, 1, 0, 0}
	trail := make([][3]int, len(fracs))
	for i := range fracs {
		trail[i] = [3]int{int(float64(targetX) * fracs[i]), dys[i], dts[i]}
	}
	return trail
}

func newTestService(t *testing.T) (*Service, *MemoryStore, *time.Time) {
	t.Helper()
	clock := time.Date(2026, 12, 28, 9, 0, 0, 0, time.UTC)
	store := NewMemoryStore()
	store.now = func() time.Time { return clock }
	svc := NewService(store, ratelimit.NewMemoryLimiter())
	svc.now = func() time.Time { return clock }
	return svc, store, &clock
}

func TestPuzzlePNGDimensionsAndCompactSize(t *testing.T) {
	p, err := generatePuzzle()
	if err != nil {
		t.Fatalf("generatePuzzle: %v", err)
	}
	bgRaw, err := base64.StdEncoding.DecodeString(p.bgPNG)
	if err != nil {
		t.Fatalf("decode bg base64: %v", err)
	}
	pieceRaw, err := base64.StdEncoding.DecodeString(p.piecePNG)
	if err != nil {
		t.Fatalf("decode piece base64: %v", err)
	}
	bgImg, err := png.Decode(bytes.NewReader(bgRaw))
	if err != nil {
		t.Fatalf("decode bg png: %v", err)
	}
	pieceImg, err := png.Decode(bytes.NewReader(pieceRaw))
	if err != nil {
		t.Fatalf("decode piece png: %v", err)
	}
	if bgImg.Bounds().Dx() != Width || bgImg.Bounds().Dy() != Height {
		t.Fatalf("bg dims = %v, want %dx%d", bgImg.Bounds(), Width, Height)
	}
	if pieceImg.Bounds().Dx() != PieceSize || pieceImg.Bounds().Dy() != PieceSize {
		t.Fatalf("piece dims = %v, want %dx%d", pieceImg.Bounds(), PieceSize, PieceSize)
	}
	if total := len(p.bgPNG) + len(p.piecePNG); total >= 16000 {
		t.Fatalf("combined base64 size = %d bytes, want < 16000", total)
	}
	t.Logf("bg_b64=%d piece_b64=%d total=%d target=(%d,%d)", len(p.bgPNG), len(p.piecePNG), len(p.bgPNG)+len(p.piecePNG), p.targetX, p.targetY)
}

func TestIssueVerifyConsumeAndEdgeCases(t *testing.T) {
	ctx := context.Background()
	ip := netip.MustParseAddr("192.0.2.5")
	svc, store, clock := newTestService(t)

	// Invalid purpose rejected.
	if _, err := svc.Issue(ctx, "login", ip); !errors.Is(err, ErrInvalidPurpose) {
		t.Fatalf("Issue invalid purpose err = %v, want ErrInvalidPurpose", err)
	}

	// Valid flow: Issue -> Verify -> Consume -> replay rejected.
	ch, err := svc.Issue(ctx, PurposeRegister, ip)
	if err != nil {
		t.Fatalf("Issue: %v", err)
	}
	rec := store.challenges[ch.ChallengeID].rec
	*clock = clock.Add(500 * time.Millisecond)

	pass, err := svc.Verify(ctx, VerifyInput{
		ChallengeID: ch.ChallengeID,
		X:           rec.TargetX + 2,
		DurationMs:  445,
		Trail:       humanTrail(rec.TargetX + 2),
	}, ip)
	if err != nil {
		t.Fatalf("Verify valid: %v", err)
	}
	// Wrong purpose fails AND consumes single-use token.
	if err := svc.Consume(ctx, PurposeDeleteAccount, pass.CaptchaToken); !errors.Is(err, ErrRequired) {
		t.Fatalf("Consume wrong purpose err = %v, want ErrRequired", err)
	}
	if err := svc.Consume(ctx, PurposeRegister, pass.CaptchaToken); !errors.Is(err, ErrRequired) {
		t.Fatalf("Consume after mismatch err = %v, want ErrRequired", err)
	}

	// Fresh token succeeds once, then replay fails.
	ch2, err := svc.Issue(ctx, PurposeDeleteAccount, ip)
	if err != nil {
		t.Fatalf("Issue2: %v", err)
	}
	rec2 := store.challenges[ch2.ChallengeID].rec
	*clock = clock.Add(600 * time.Millisecond)
	pass2, err := svc.Verify(ctx, VerifyInput{
		ChallengeID: ch2.ChallengeID,
		X:           rec2.TargetX,
		DurationMs:  445,
		Trail:       humanTrail(rec2.TargetX),
	}, ip)
	if err != nil {
		t.Fatalf("Verify2: %v", err)
	}
	if err := svc.Consume(ctx, PurposeDeleteAccount, pass2.CaptchaToken); err != nil {
		t.Fatalf("Consume valid: %v", err)
	}
	if err := svc.Consume(ctx, PurposeDeleteAccount, pass2.CaptchaToken); !errors.Is(err, ErrRequired) {
		t.Fatalf("Consume replay err = %v, want ErrRequired", err)
	}

	// Wrong X fails and invalidates challenge (cannot retry same challenge ID).
	ch3, err := svc.Issue(ctx, PurposeRegister, ip)
	if err != nil {
		t.Fatalf("Issue3: %v", err)
	}
	rec3 := store.challenges[ch3.ChallengeID].rec
	*clock = clock.Add(500 * time.Millisecond)
	if _, err := svc.Verify(ctx, VerifyInput{
		ChallengeID: ch3.ChallengeID,
		X:           rec3.TargetX + 25,
		DurationMs:  445,
		Trail:       humanTrail(rec3.TargetX + 25),
	}, ip); !errors.Is(err, ErrFailed) {
		t.Fatalf("Verify wrong X err = %v, want ErrFailed", err)
	}
	if _, err := svc.Verify(ctx, VerifyInput{
		ChallengeID: ch3.ChallengeID,
		X:           rec3.TargetX,
		DurationMs:  445,
		Trail:       humanTrail(rec3.TargetX),
	}, ip); !errors.Is(err, ErrFailed) {
		t.Fatalf("Verify retry same challenge err = %v, want ErrFailed", err)
	}

	// Instant < 180ms drag fails.
	ch4, err := svc.Issue(ctx, PurposeRegister, ip)
	if err != nil {
		t.Fatalf("Issue4: %v", err)
	}
	rec4 := store.challenges[ch4.ChallengeID].rec
	*clock = clock.Add(100 * time.Millisecond)
	if _, err := svc.Verify(ctx, VerifyInput{
		ChallengeID: ch4.ChallengeID,
		X:           rec4.TargetX,
		DurationMs:  445,
		Trail:       humanTrail(rec4.TargetX),
	}, ip); !errors.Is(err, ErrFailed) {
		t.Fatalf("Verify instant drag err = %v, want ErrFailed", err)
	}

	// Constant-velocity linear bot ramp fails.
	ch5, err := svc.Issue(ctx, PurposeRegister, ip)
	if err != nil {
		t.Fatalf("Issue5: %v", err)
	}
	rec5 := store.challenges[ch5.ChallengeID].rec
	*clock = clock.Add(500 * time.Millisecond)
	botTrail := make([][3]int, 0, 8)
	step := rec5.TargetX / 6
	for i := range 7 {
		botTrail = append(botTrail, [3]int{i * step, 0, i * 50})
	}
	botX := botTrail[len(botTrail)-1][0]
	if _, err := svc.Verify(ctx, VerifyInput{
		ChallengeID: ch5.ChallengeID,
		X:           botX,
		DurationMs:  300,
		Trail:       botTrail,
	}, ip); !errors.Is(err, ErrFailed) {
		t.Fatalf("Verify linear bot trail err = %v, want ErrFailed", err)
	}
}
