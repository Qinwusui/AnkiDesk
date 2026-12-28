package turnusage

import (
	"context"
	"errors"
	"math"
	"time"

	"github.com/jackc/pgx/v5"
)

// A dedicated connection owns a session lock. Never hold a DB transaction
// open during Cloudflare requests. Closing the connection releases the lock.
func lockCollector(ctx context.Context, conn *pgx.Conn) error {
	var acquired bool
	err := conn.QueryRow(ctx, `SELECT pg_try_advisory_lock(17820411, 20261228)`).Scan(&acquired)
	if err != nil {
		return errors.New("TURN monitor cannot acquire database lock")
	}
	if !acquired {
		return errors.New("another TURN monitor is running")
	}
	return nil
}

// Load reads and validates one complete account snapshot, also inside an admission transaction.
func Load(ctx context.Context, conn interface {
	QueryRow(context.Context, string, ...any) pgx.Row
}, account string, start, end time.Time) (Snapshot, error) {
	var s Snapshot
	const readSnapshot = `SELECT snapshot FROM turn_usage_snapshots WHERE account_id=$1 AND period_start=$2`
	var err error
	if _, transactional := conn.(pgx.Tx); transactional {
		// A sample that crosses a stop threshold must not commit between the
		// authorization decision and its slot/credential write.
		err = conn.QueryRow(ctx, readSnapshot+` FOR SHARE`, account, start).Scan(&s)
	} else {
		err = conn.QueryRow(ctx, readSnapshot, account, start).Scan(&s)
	}
	if errors.Is(err, pgx.ErrNoRows) {
		return Snapshot{Start: start, End: end}, nil
	}
	if err != nil {
		return Snapshot{}, errors.New("cannot read TURN usage snapshot; verify database and migrations")
	}
	if !s.Start.Equal(start) || !s.End.Equal(end) || !s.valid() {
		return Snapshot{}, errors.New("invalid TURN usage snapshot")
	}
	return s, nil
}

func (s Snapshot) valid() bool {
	if s.Polled.IsZero() || s.Samples < 0 || s.Samples > 2 || s.HighWater < s.Observed || s.Observed < 0 {
		return false
	}
	if s.Through.IsZero() {
		return s.Failure != "" && len(s.Windows) == 0 && s.Observed == 0 && s.Samples == 0
	}
	if !s.Through.After(s.Start) || s.Through.After(s.End) || s.Through.After(s.Polled) {
		return false
	}
	cursor := s.Start
	var sum int64
	for _, w := range s.Windows {
		if !w.Start.Equal(cursor) || !w.End.After(cursor) || !w.End.Equal(minTime(cursor.Add(24*time.Hour), s.Through)) || w.Bytes < 0 || w.Bytes > math.MaxInt64-sum || w.Empty && w.Bytes != 0 {
			return false
		}
		sum += w.Bytes
		cursor = w.End
	}
	return cursor.Equal(s.Through) && sum == s.Observed
}

func save(ctx context.Context, conn *pgx.Conn, account string, s Snapshot) error {
	if !s.valid() {
		return errors.New("refusing invalid TURN usage snapshot")
	}
	_, err := conn.Exec(ctx, `INSERT INTO turn_usage_snapshots(account_id,period_start,snapshot)
		VALUES ($1,$2,$3) ON CONFLICT (account_id,period_start) DO UPDATE SET snapshot=excluded.snapshot`, account, s.Start, s)
	if err != nil {
		return errors.New("failed to persist TURN usage snapshot")
	}
	return nil
}
