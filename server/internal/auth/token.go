package auth

import (
	"crypto/ed25519"
	"errors"
	"fmt"
	"time"

	"github.com/golang-jwt/jwt/v5"
)

const tokenIssuer = "ankidesk"

// ErrInvalidAccessToken reports a malformed, expired, or unverified JWT.
var ErrInvalidAccessToken = errors.New("auth: invalid access token")

// AccessClaims carries the authenticated user's ID and current token version.
type AccessClaims struct {
	UserID       string
	TokenVersion int32
}

// TokenManager signs and verifies short-lived EdDSA access tokens.
type TokenManager struct {
	key ed25519.PrivateKey
	ttl time.Duration
	now func() time.Time
}

// NewTokenManager returns a TokenManager signing tokens valid for ttl.
func NewTokenManager(key ed25519.PrivateKey, ttl time.Duration) *TokenManager {
	return &TokenManager{key: key, ttl: ttl, now: time.Now}
}

type jwtClaims struct {
	Ver int32 `json:"ver"`
	jwt.RegisteredClaims
}

// Issue returns a signed EdDSA JWT and its lifetime.
func (m *TokenManager) Issue(c AccessClaims) (string, time.Duration, error) {
	now := m.now()
	claims := jwtClaims{
		Ver: c.TokenVersion,
		RegisteredClaims: jwt.RegisteredClaims{
			Issuer:    tokenIssuer,
			Subject:   c.UserID,
			IssuedAt:  jwt.NewNumericDate(now),
			ExpiresAt: jwt.NewNumericDate(now.Add(m.ttl)),
		},
	}
	signed, err := jwt.NewWithClaims(jwt.SigningMethodEdDSA, claims).SignedString(m.key)
	if err != nil {
		return "", 0, fmt.Errorf("auth: signing access token: %w", err)
	}
	return signed, m.ttl, nil
}

// Verify parses and validates token, returning its AccessClaims.
func (m *TokenManager) Verify(token string) (AccessClaims, error) {
	var claims jwtClaims
	_, err := jwt.ParseWithClaims(token, &claims,
		func(*jwt.Token) (any, error) { return m.key.Public(), nil },
		jwt.WithValidMethods([]string{jwt.SigningMethodEdDSA.Alg()}),
		jwt.WithIssuer(tokenIssuer),
		jwt.WithExpirationRequired(),
		jwt.WithTimeFunc(m.now),
	)
	if err != nil || claims.Subject == "" {
		return AccessClaims{}, ErrInvalidAccessToken
	}
	return AccessClaims{UserID: claims.Subject, TokenVersion: claims.Ver}, nil
}
