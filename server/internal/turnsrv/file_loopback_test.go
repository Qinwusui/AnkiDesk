package turnsrv

import (
	"crypto/rand"
	"github.com/google/uuid"
	"os"
	"path/filepath"
	"testing"
	"time"
)

// Opt-in, loopback only. A new random secret and a single approved allocation scope per run.
func TestFileRelayFixture(t *testing.T) {
	dir := os.Getenv("ANKIDESK_TEST_RELAY_DIR")
	if dir == "" {
		t.Skip("enabled by scripts/test-file-relay.sh")
	}
	sid := uuid.NewString()
	secret := make([]byte, 32)
	if _, err := rand.Read(secret); err != nil {
		t.Fatal(err)
	}
	srv, err := Start(Config{ListenAddr: "127.0.0.1:0", PublicIP: "127.0.0.1", Secret: secret, IsSessionActive: func(id string) bool { return id == sid }})
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = srv.Close() }()
	ice := srv.IssueCredentials(sid, 3*time.Minute)
	if err := os.WriteFile(filepath.Join(dir, "temp"), []byte(ice.Urls[1]+"\n"+ice.Username+"\n"+ice.Credential+"\n"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(filepath.Join(dir, "temp"), filepath.Join(dir, "relay")); err != nil {
		t.Fatal(err)
	}
	until := time.Now().Add(160 * time.Second)
	for time.Now().Before(until) {
		if _, err := os.Stat(filepath.Join(dir, "done")); err == nil {
			return
		}
		time.Sleep(100 * time.Millisecond)
	}
	t.Fatal("test process did not exit")
}
