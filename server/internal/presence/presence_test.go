package presence

import (
	"testing"
	"time"
)

func TestMemoryStoreLifecycle(t *testing.T) {
	now := time.Unix(2000, 0)
	st := &MemoryStore{now: func() time.Time { return now }, expires: map[string]time.Time{}}
	ctx := t.Context()

	if err := st.MarkOnline(ctx, "d1", 45*time.Second); err != nil {
		t.Fatal(err)
	}
	if err := st.MarkOnline(ctx, "d2", 45*time.Second); err != nil {
		t.Fatal(err)
	}
	set, err := st.OnlineSet(ctx, []string{"d1", "d2", "d3"})
	if err != nil {
		t.Fatal(err)
	}
	if !set["d1"] || !set["d2"] || set["d3"] {
		t.Fatalf("unexpected set: %+v", set)
	}

	if err := st.MarkOffline(ctx, "d1"); err != nil {
		t.Fatal(err)
	}
	if ok, _ := st.IsOnline(ctx, "d1"); ok {
		t.Fatal("d1 still online after MarkOffline")
	}

	now = now.Add(45 * time.Second)
	if ok, _ := st.IsOnline(ctx, "d2"); ok {
		t.Fatal("d2 still online after TTL expired")
	}
}
