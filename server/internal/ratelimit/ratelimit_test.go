package ratelimit

import (
	"testing"
	"time"
)

func TestMemoryLimiterWindow(t *testing.T) {
	now := time.Unix(1000, 0)
	lim := &MemoryLimiter{now: func() time.Time { return now }, windows: map[string]*memoryWindow{}}
	ctx := t.Context()

	for i := range 2 {
		d, err := lim.Allow(ctx, "k", 2, time.Minute)
		if err != nil || !d.Allowed {
			t.Fatalf("attempt %d: got %+v, err %v", i, d, err)
		}
	}
	d, err := lim.Allow(ctx, "k", 2, time.Minute)
	if err != nil || d.Allowed || d.RetryAfter != time.Minute {
		t.Fatalf("third attempt: got %+v, err %v", d, err)
	}

	now = now.Add(time.Minute)
	d, err = lim.Allow(ctx, "k", 2, time.Minute)
	if err != nil || !d.Allowed {
		t.Fatalf("after window reset: got %+v, err %v", d, err)
	}
}
