// Package presence tracks short-lived device online state.
package presence

import (
	"context"
	"errors"
	"fmt"
	"sync"
	"time"

	"github.com/redis/go-redis/v9"
)

const keyPrefix = "presence:device:"

// Store tracks whether devices are currently online.
type Store interface {
	MarkOnline(ctx context.Context, deviceID string, ttl time.Duration) error
	MarkOffline(ctx context.Context, deviceID string) error
	IsOnline(ctx context.Context, deviceID string) (bool, error)
	OnlineSet(ctx context.Context, deviceIDs []string) (map[string]bool, error)
}

// RedisStore stores device presence keys in Redis with a TTL.
type RedisStore struct {
	client *redis.Client
}

// NewRedisStore returns a Redis-backed presence Store.
func NewRedisStore(client *redis.Client) *RedisStore {
	return &RedisStore{client: client}
}

// MarkOnline records deviceID as online for ttl.
func (s *RedisStore) MarkOnline(ctx context.Context, deviceID string, ttl time.Duration) error {
	if err := s.client.Set(ctx, keyPrefix+deviceID, "1", ttl).Err(); err != nil {
		return fmt.Errorf("presence: mark online: %w", err)
	}
	return nil
}

// MarkOffline deletes the presence key for deviceID immediately.
func (s *RedisStore) MarkOffline(ctx context.Context, deviceID string) error {
	if err := s.client.Del(ctx, keyPrefix+deviceID).Err(); err != nil {
		return fmt.Errorf("presence: mark offline: %w", err)
	}
	return nil
}

// IsOnline reports whether deviceID currently has an active presence key.
func (s *RedisStore) IsOnline(ctx context.Context, deviceID string) (bool, error) {
	err := s.client.Get(ctx, keyPrefix+deviceID).Err()
	if errors.Is(err, redis.Nil) {
		return false, nil
	}
	if err != nil {
		return false, fmt.Errorf("presence: checking online: %w", err)
	}
	return true, nil
}

// OnlineSet returns a map from deviceID to online boolean for all requested IDs.
func (s *RedisStore) OnlineSet(ctx context.Context, deviceIDs []string) (map[string]bool, error) {
	out := make(map[string]bool, len(deviceIDs))
	if len(deviceIDs) == 0 {
		return out, nil
	}
	keys := make([]string, len(deviceIDs))
	for i, id := range deviceIDs {
		keys[i] = keyPrefix + id
	}
	vals, err := s.client.MGet(ctx, keys...).Result()
	if err != nil {
		return nil, fmt.Errorf("presence: reading online set: %w", err)
	}
	for i, id := range deviceIDs {
		out[id] = vals[i] != nil
	}
	return out, nil
}

// MemoryStore is an in-memory presence Store for unit tests.
type MemoryStore struct {
	mu      sync.Mutex
	now     func() time.Time
	expires map[string]time.Time
}

// NewMemoryStore creates an in-memory presence Store.
func NewMemoryStore() *MemoryStore {
	return &MemoryStore{now: time.Now, expires: map[string]time.Time{}}
}

// MarkOnline marks deviceID online in memory until now + ttl.
func (s *MemoryStore) MarkOnline(_ context.Context, deviceID string, ttl time.Duration) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.expires[deviceID] = s.now().Add(ttl)
	return nil
}

// MarkOffline removes deviceID from the online map.
func (s *MemoryStore) MarkOffline(_ context.Context, deviceID string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	delete(s.expires, deviceID)
	return nil
}

// IsOnline reports whether deviceID is currently online.
func (s *MemoryStore) IsOnline(_ context.Context, deviceID string) (bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.isOnlineLocked(deviceID), nil
}

// OnlineSet returns the online status for each ID in deviceIDs.
func (s *MemoryStore) OnlineSet(_ context.Context, deviceIDs []string) (map[string]bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := make(map[string]bool, len(deviceIDs))
	for _, id := range deviceIDs {
		out[id] = s.isOnlineLocked(id)
	}
	return out, nil
}

func (s *MemoryStore) isOnlineLocked(deviceID string) bool {
	exp, ok := s.expires[deviceID]
	if !ok {
		return false
	}
	if !s.now().Before(exp) {
		delete(s.expires, deviceID)
		return false
	}
	return true
}
