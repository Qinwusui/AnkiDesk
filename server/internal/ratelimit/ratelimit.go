// Package ratelimit implements fixed-window request rate limiting.
package ratelimit

import (
	"context"
	"fmt"
	"sync"
	"time"

	"github.com/redis/go-redis/v9"
)

// Decision reports whether an action is allowed within the current window.
type Decision struct {
	Allowed    bool
	RetryAfter time.Duration
}

// Limiter checks and increments counters per key.
type Limiter interface {
	Allow(ctx context.Context, key string, limit int, window time.Duration) (Decision, error)
}

var windowScript = redis.NewScript(`
local count = redis.call('INCR', KEYS[1])
local ttl = redis.call('PTTL', KEYS[1])
if ttl < 0 then
  redis.call('PEXPIRE', KEYS[1], ARGV[1])
  ttl = tonumber(ARGV[1])
end
return {count, ttl}
`)

// RedisLimiter stores rate-limit counters in Redis under "rl:".
type RedisLimiter struct {
	client redis.Scripter
}

// NewRedisLimiter returns a Redis-backed Limiter.
func NewRedisLimiter(client redis.Scripter) *RedisLimiter {
	return &RedisLimiter{client: client}
}

// Allow increments the counter for key and returns whether the limit is exceeded.
func (r *RedisLimiter) Allow(ctx context.Context, key string, limit int, window time.Duration) (Decision, error) {
	res, err := windowScript.Run(ctx, r.client, []string{"rl:" + key}, window.Milliseconds()).Int64Slice()
	if err != nil {
		return Decision{}, fmt.Errorf("ratelimit: %w", err)
	}
	if len(res) != 2 {
		return Decision{}, fmt.Errorf("ratelimit: unexpected script result %v", res)
	}
	if res[0] > int64(limit) {
		return Decision{RetryAfter: max(time.Millisecond, time.Duration(res[1])*time.Millisecond)}, nil
	}
	return Decision{Allowed: true}, nil
}

type memoryWindow struct {
	count int
	ends  time.Time
}

// MemoryLimiter is an in-memory Limiter for unit tests.
type MemoryLimiter struct {
	mu      sync.Mutex
	now     func() time.Time
	windows map[string]*memoryWindow
}

// NewMemoryLimiter creates an in-memory Limiter.
func NewMemoryLimiter() *MemoryLimiter {
	return &MemoryLimiter{now: time.Now, windows: map[string]*memoryWindow{}}
}

// Allow increments the counter for key in memory.
func (m *MemoryLimiter) Allow(_ context.Context, key string, limit int, window time.Duration) (Decision, error) {
	m.mu.Lock()
	defer m.mu.Unlock()

	now := m.now()
	w := m.windows[key]
	if w == nil || !now.Before(w.ends) {
		w = &memoryWindow{ends: now.Add(window)}
		m.windows[key] = w
	}
	w.count++
	if w.count > limit {
		return Decision{RetryAfter: w.ends.Sub(now)}, nil
	}
	return Decision{Allowed: true}, nil
}
