package auth

import (
	"bytes"
	"crypto/ed25519"
	"errors"
	"testing"
	"time"
)

func TestPasswordHashAndVerify(t *testing.T) {
	h := PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1}
	encoded, err := h.Hash("correct horse battery staple")
	if err != nil {
		t.Fatalf("Hash: %v", err)
	}
	ok, err := VerifyPassword(encoded, "correct horse battery staple")
	if err != nil || !ok {
		t.Fatalf("VerifyPassword valid = (%v, %v), want (true, nil)", ok, err)
	}
	ok, err = VerifyPassword(encoded, "wrong")
	if err != nil || ok {
		t.Fatalf("VerifyPassword wrong = (%v, %v), want (false, nil)", ok, err)
	}
	if _, err := VerifyPassword("not-phc", "x"); !errors.Is(err, ErrMalformedHash) {
		t.Fatalf("malformed hash err = %v, want ErrMalformedHash", err)
	}
}

func TestTokenIssueAndVerify(t *testing.T) {
	_, priv, err := ed25519.GenerateKey(nil)
	if err != nil {
		t.Fatal(err)
	}
	now := time.Unix(1_700_000_000, 0)
	tm := &TokenManager{key: priv, ttl: 10 * time.Minute, now: func() time.Time { return now }}
	tok, ttl, err := tm.Issue(AccessClaims{UserID: "user-1", TokenVersion: 3})
	if err != nil || ttl != 10*time.Minute {
		t.Fatalf("Issue = (%v, %v)", ttl, err)
	}
	claims, err := tm.Verify(tok)
	if err != nil || claims.UserID != "user-1" || claims.TokenVersion != 3 {
		t.Fatalf("Verify = (%+v, %v)", claims, err)
	}

	now = now.Add(11 * time.Minute)
	if _, err := tm.Verify(tok); !errors.Is(err, ErrInvalidAccessToken) {
		t.Fatalf("expired Verify err = %v, want ErrInvalidAccessToken", err)
	}
}

func TestOpaqueAndCode(t *testing.T) {
	tok, hash, err := NewOpaqueToken()
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(hash, HashOpaqueToken(tok)) {
		t.Fatal("HashOpaqueToken mismatch")
	}
	code, err := NewVerificationCode()
	if err != nil || len(code) != 6 {
		t.Fatalf("NewVerificationCode = (%q, %v)", code, err)
	}
}
