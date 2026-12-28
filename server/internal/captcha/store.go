// Package captcha implements a self-hosted, single-use slider puzzle CAPTCHA.
package captcha

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"sync"
	"time"

	"github.com/redis/go-redis/v9"
)

const (
	challengePrefix = "captcha:ch:"
	passPrefix      = "captcha:pass:"
)

// ChallengeRecord is persisted while a puzzle awaits completion.
type ChallengeRecord struct {
	Purpose   string `json:"purpose"`
	TargetX   int    `json:"target_x"`
	CreatedAt int64  `json:"created_at"`
}

// Store persists single-use puzzle challenges and pass tokens.
type Store interface {
	SaveChallenge(ctx context.Context, id string, rec ChallengeRecord, ttl time.Duration) error
	PopChallenge(ctx context.Context, id string) (ChallengeRecord, bool, error)
	SavePass(ctx context.Context, tokenHash, purpose string, ttl time.Duration) error
	PopPass(ctx context.Context, tokenHash string) (string, bool, error)
}

// RedisStore stores single-use challenges and pass tokens in Redis using GETDEL.
type RedisStore struct {
	client *redis.Client
}

// NewRedisStore creates a Redis-backed Store.
func NewRedisStore(client *redis.Client) *RedisStore {
	return &RedisStore{client: client}
}

func (s *RedisStore) SaveChallenge(ctx context.Context, id string, rec ChallengeRecord, ttl time.Duration) error {
	raw, err := json.Marshal(rec)
	if err != nil {
		return fmt.Errorf("captcha: marshal challenge: %w", err)
	}
	if err := s.client.Set(ctx, challengePrefix+id, raw, ttl).Err(); err != nil {
		return fmt.Errorf("captcha: save challenge: %w", err)
	}
	return nil
}

func (s *RedisStore) PopChallenge(ctx context.Context, id string) (ChallengeRecord, bool, error) {
	raw, err := s.client.GetDel(ctx, challengePrefix+id).Result()
	if errors.Is(err, redis.Nil) {
		return ChallengeRecord{}, false, nil
	}
	if err != nil {
		return ChallengeRecord{}, false, fmt.Errorf("captcha: pop challenge: %w", err)
	}
	var rec ChallengeRecord
	if err := json.Unmarshal([]byte(raw), &rec); err != nil {
		return ChallengeRecord{}, false, nil
	}
	return rec, true, nil
}

func (s *RedisStore) SavePass(ctx context.Context, tokenHash, purpose string, ttl time.Duration) error {
	if err := s.client.Set(ctx, passPrefix+tokenHash, purpose, ttl).Err(); err != nil {
		return fmt.Errorf("captcha: save pass: %w", err)
	}
	return nil
}

func (s *RedisStore) PopPass(ctx context.Context, tokenHash string) (string, bool, error) {
	val, err := s.client.GetDel(ctx, passPrefix+tokenHash).Result()
	if errors.Is(err, redis.Nil) {
		return "", false, nil
	}
	if err != nil {
		return "", false, fmt.Errorf("captcha: pop pass: %w", err)
	}
	return val, true, nil
}

type memChallenge struct {
	rec     ChallengeRecord
	expires time.Time
}

type memPass struct {
	purpose string
	expires time.Time
}

// MemoryStore is a thread-safe in-memory Store for unit tests.
type MemoryStore struct {
	mu         sync.Mutex
	now        func() time.Time
	challenges map[string]memChallenge
	passes     map[string]memPass
}

// NewMemoryStore creates an in-memory Store.
func NewMemoryStore() *MemoryStore {
	return &MemoryStore{
		now:        time.Now,
		challenges: map[string]memChallenge{},
		passes:     map[string]memPass{},
	}
}

func (m *MemoryStore) SaveChallenge(_ context.Context, id string, rec ChallengeRecord, ttl time.Duration) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.challenges[id] = memChallenge{rec: rec, expires: m.now().Add(ttl)}
	return nil
}

func (m *MemoryStore) PopChallenge(_ context.Context, id string) (ChallengeRecord, bool, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	entry, ok := m.challenges[id]
	if !ok {
		return ChallengeRecord{}, false, nil
	}
	delete(m.challenges, id)
	if !m.now().Before(entry.expires) {
		return ChallengeRecord{}, false, nil
	}
	return entry.rec, true, nil
}

func (m *MemoryStore) SavePass(_ context.Context, tokenHash, purpose string, ttl time.Duration) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.passes[tokenHash] = memPass{purpose: purpose, expires: m.now().Add(ttl)}
	return nil
}

func (m *MemoryStore) PopPass(_ context.Context, tokenHash string) (string, bool, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	entry, ok := m.passes[tokenHash]
	if !ok {
		return "", false, nil
	}
	delete(m.passes, tokenHash)
	if !m.now().Before(entry.expires) {
		return "", false, nil
	}
	return entry.purpose, true, nil
}
