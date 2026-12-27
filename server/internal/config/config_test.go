package config

import (
	"crypto/ed25519"
	"encoding/base64"
	"log/slog"
	"strings"
	"testing"
)

func env(m map[string]string) func(string) string {
	return func(k string) string { return m[k] }
}

func testSeedB64() string {
	seed := make([]byte, ed25519.SeedSize)
	for i := range seed {
		seed[i] = byte(i + 1)
	}
	return base64.StdEncoding.EncodeToString(seed)
}

func TestLoadDefaults(t *testing.T) {
	cfg, err := Load(env(map[string]string{
		"ANKIDESK_DATABASE_URL":    "postgres://127.0.0.1:5432/ankidesk",
		"ANKIDESK_REDIS_URL":       "redis://127.0.0.1:6379/0",
		"ANKIDESK_JWT_PRIVATE_KEY": testSeedB64(),
	}))
	if err != nil {
		t.Fatalf("Load: %v", err)
	}
	if cfg.HTTPAddr != ":8080" {
		t.Errorf("HTTPAddr = %q, want :8080", cfg.HTTPAddr)
	}
	if cfg.TURNAddr != ":3478" || cfg.TURNRelayMin != 52000 || cfg.TURNRelayMax != 52040 {
		t.Errorf("TURN defaults unexpected: %q %d-%d", cfg.TURNAddr, cfg.TURNRelayMin, cfg.TURNRelayMax)
	}
	if len(cfg.TURNSecret) != 32 {
		t.Errorf("TURNSecret len = %d, want 32", len(cfg.TURNSecret))
	}
	if cfg.LogLevel != slog.LevelInfo {
		t.Errorf("LogLevel = %v, want info", cfg.LogLevel)
	}
	if len(cfg.JWTPrivateKey) != ed25519.PrivateKeySize {
		t.Errorf("JWTPrivateKey length = %d, want %d", len(cfg.JWTPrivateKey), ed25519.PrivateKeySize)
	}
}

func TestLoadOverrides(t *testing.T) {
	cfg, err := Load(env(map[string]string{
		"ANKIDESK_HTTP_ADDR":                   "127.0.0.1:9000",
		"ANKIDESK_DATABASE_URL":                "postgres://x",
		"ANKIDESK_REDIS_URL":                   "redis://x",
		"ANKIDESK_JWT_PRIVATE_KEY":             testSeedB64(),
		"ANKIDESK_TURN_ADDR":                   ":5349",
		"ANKIDESK_TURN_PUBLIC_IP":              "192.0.2.18",
		"ANKIDESK_TURN_RELAY_MIN":              "52001",
		"ANKIDESK_TURN_RELAY_MAX":              "52040",
		"ANKIDESK_TURN_SECRET":                 testSeedB64(),
		"ANKIDESK_TEST_TAMPER_SDP_FINGERPRINT": "1",
		"ANKIDESK_LOG_LEVEL":                   "debug",
		"ANKIDESK_SMTP_ADDR":                   "smtp.example.com:587",
		"ANKIDESK_SMTP_FROM":                   "noreply@example.com",
	}))
	if err != nil {
		t.Fatalf("Load: %v", err)
	}
	if cfg.HTTPAddr != "127.0.0.1:9000" || cfg.LogLevel != slog.LevelDebug || cfg.SMTPAddr != "smtp.example.com:587" {
		t.Errorf("got addr=%q level=%v smtp=%q", cfg.HTTPAddr, cfg.LogLevel, cfg.SMTPAddr)
	}
	if cfg.TURNAddr != ":5349" || cfg.TURNPublicIP != "192.0.2.18" || cfg.TURNRelayMin != 52001 || !cfg.TestTamperSDPFingerprint {
		t.Errorf("unexpected turn overrides: %+v", cfg)
	}
}

func TestLoadMissingRequired(t *testing.T) {
	_, err := Load(env(nil))
	if err == nil {
		t.Fatal("Load: want error for missing variables")
	}
	for _, name := range []string{"ANKIDESK_DATABASE_URL", "ANKIDESK_REDIS_URL", "ANKIDESK_JWT_PRIVATE_KEY"} {
		if !strings.Contains(err.Error(), name) {
			t.Errorf("error %q does not name %s", err, name)
		}
	}
}

func TestLoadBadJWTKey(t *testing.T) {
	_, err := Load(env(map[string]string{
		"ANKIDESK_DATABASE_URL":    "postgres://x",
		"ANKIDESK_REDIS_URL":       "redis://x",
		"ANKIDESK_JWT_PRIVATE_KEY": "not-32-bytes",
	}))
	if err == nil {
		t.Fatal("Load: want error for invalid JWT key")
	}
}

func TestLoadBadLogLevel(t *testing.T) {
	_, err := Load(env(map[string]string{
		"ANKIDESK_DATABASE_URL":    "postgres://x",
		"ANKIDESK_REDIS_URL":       "redis://x",
		"ANKIDESK_JWT_PRIVATE_KEY": testSeedB64(),
		"ANKIDESK_LOG_LEVEL":       "loud",
	}))
	if err == nil {
		t.Fatal("Load: want error for invalid log level")
	}
}
