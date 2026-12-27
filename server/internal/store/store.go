// Package store owns the PostgreSQL and Redis connections.
package store

import (
	"context"
	"fmt"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"
	"github.com/redis/go-redis/v9"
)

// Store bundles the database pool and the Redis client.
type Store struct {
	DB    *pgxpool.Pool
	Redis *redis.Client
}

// Open connects to PostgreSQL and Redis and verifies both are reachable.
func Open(ctx context.Context, databaseURL, redisURL string) (*Store, error) {
	pool, err := pgxpool.New(ctx, databaseURL)
	if err != nil {
		return nil, fmt.Errorf("store: postgres: %w", err)
	}
	opt, err := redis.ParseURL(redisURL)
	if err != nil {
		pool.Close()
		return nil, fmt.Errorf("store: redis url: %w", err)
	}
	s := &Store{DB: pool, Redis: redis.NewClient(opt)}

	pingCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	for name, err := range s.Ready(pingCtx) {
		if err != nil {
			s.Close()
			return nil, fmt.Errorf("store: %s: %w", name, err)
		}
	}
	return s, nil
}

// Ready pings each backend and reports the result by name.
func (s *Store) Ready(ctx context.Context) map[string]error {
	return map[string]error{
		"postgres": s.DB.Ping(ctx),
		"redis":    s.Redis.Ping(ctx).Err(),
	}
}

// Close releases all connections.
func (s *Store) Close() {
	s.DB.Close()
	_ = s.Redis.Close()
}
