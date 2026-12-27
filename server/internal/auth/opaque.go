package auth

import (
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"math/big"
)

const opaqueTokenBytes = 32

// NewOpaqueToken generates a 32-byte random token and its SHA-256 hash.
func NewOpaqueToken() (token string, hash []byte, err error) {
	raw := make([]byte, opaqueTokenBytes)
	if _, err := rand.Read(raw); err != nil {
		return "", nil, fmt.Errorf("auth: reading randomness: %w", err)
	}
	token = base64.RawURLEncoding.EncodeToString(raw)
	return token, HashOpaqueToken(token), nil
}

// HashOpaqueToken hashes an opaque token for database lookup.
func HashOpaqueToken(token string) []byte {
	sum := sha256.Sum256([]byte(token))
	return sum[:]
}

// NewVerificationCode returns a uniform 6-digit numeric verification code.
func NewVerificationCode() (string, error) {
	n, err := rand.Int(rand.Reader, big.NewInt(1_000_000))
	if err != nil {
		return "", fmt.Errorf("auth: reading randomness: %w", err)
	}
	return fmt.Sprintf("%06d", n), nil
}
