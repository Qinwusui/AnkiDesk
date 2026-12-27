package store_test

import (
	"errors"
	"fmt"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/store"
	"github.com/Qinwusui/AnkiDesk/server/internal/store/db"
)

// PostgreSQL error codes.
const (
	uniqueViolation = "23505"
	checkViolation  = "23514"
)

func pgCode(err error) string {
	var pgErr *pgconn.PgError
	if errors.As(err, &pgErr) {
		return pgErr.Code
	}
	return ""
}

// Needs a scratch PostgreSQL database; the CI service provides one.
func TestIntegrationMigrateAndQueries(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("ANKIDESK_TEST_DATABASE_URL is not set; use a disposable test database")
	}
	ctx := t.Context()

	if _, err := store.Migrate(ctx, url); err != nil {
		t.Fatalf("Migrate: %v", err)
	}
	if again, err := store.Migrate(ctx, url); err != nil || again != 0 {
		t.Fatalf("second Migrate applied %d migrations, err %v; want 0 and no error", again, err)
	}

	pool, err := pgxpool.New(ctx, url)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(pool.Close)
	q := db.New(pool)

	email := fmt.Sprintf("User-%d@Example.com", time.Now().UnixNano())
	hash := "not-a-real-hash"
	user, err := q.CreateUser(ctx, db.CreateUserParams{Email: email, PasswordHash: &hash, Locale: "zh-CN"})
	if err != nil {
		t.Fatalf("CreateUser: %v", err)
	}
	if !user.ID.Valid || user.ID.Bytes[6]>>4 != 7 {
		t.Errorf("user id %x is not a version 7 UUID", user.ID.Bytes)
	}
	if user.EmailVerifiedAt.Valid {
		t.Error("a new user is already marked as verified")
	}

	// Email addresses compare without regard to case.
	found, err := q.GetUserByEmail(ctx, strings.ToLower(email))
	if err != nil || found.ID != user.ID {
		t.Fatalf("GetUserByEmail with lower case: id %x, err %v", found.ID.Bytes, err)
	}
	if _, err := q.CreateUser(ctx, db.CreateUserParams{Email: strings.ToUpper(email), Locale: "en"}); pgCode(err) != uniqueViolation {
		t.Errorf("duplicate email in another case: err = %v, want a unique violation", err)
	}

	if err := q.MarkEmailVerified(ctx, user.ID); err != nil {
		t.Fatalf("MarkEmailVerified: %v", err)
	}
	if found, err = q.GetUserByID(ctx, user.ID); err != nil || !found.EmailVerifiedAt.Valid {
		t.Errorf("after MarkEmailVerified: verified %v, err %v", found.EmailVerifiedAt.Valid, err)
	}

	key := make([]byte, 32)
	device, err := q.CreateDevice(ctx, db.CreateDeviceParams{UserID: user.ID, Name: "Mac mini", Platform: "macos", PublicKey: key})
	if err != nil {
		t.Fatalf("CreateDevice: %v", err)
	}
	if _, err := q.CreateDevice(ctx, db.CreateDeviceParams{UserID: user.ID, Name: "x", Platform: "plan9", PublicKey: key}); pgCode(err) != checkViolation {
		t.Errorf("unknown platform: err = %v, want a check violation", err)
	}
	if _, err := q.CreateDevice(ctx, db.CreateDeviceParams{UserID: user.ID, Name: "x", Platform: "linux", PublicKey: key[:31]}); pgCode(err) != checkViolation {
		t.Errorf("short public key: err = %v, want a check violation", err)
	}

	devices, err := q.ListDevicesByUser(ctx, user.ID)
	if err != nil || len(devices) != 1 || devices[0].ID != device.ID {
		t.Fatalf("ListDevicesByUser: %d devices, err %v; want the one created", len(devices), err)
	}
	if revoked, err := q.RevokeDevice(ctx, db.RevokeDeviceParams{ID: device.ID, UserID: user.ID}); err != nil || revoked != 1 {
		t.Fatalf("RevokeDevice: %d rows, err %v; want 1", revoked, err)
	}
	if revoked, err := q.RevokeDevice(ctx, db.RevokeDeviceParams{ID: device.ID, UserID: user.ID}); err != nil || revoked != 0 {
		t.Errorf("revoking twice: %d rows, err %v; want 0", revoked, err)
	}
	if devices, err = q.ListDevicesByUser(ctx, user.ID); err != nil || len(devices) != 0 {
		t.Errorf("after revoking: %d devices, err %v; want none", len(devices), err)
	}
}
