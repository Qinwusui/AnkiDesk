package config

import (
	"testing"
)

func TestExternalTURNConfig(t *testing.T) {
	base := map[string]string{"ANKIDESK_DATABASE_URL": "postgres://x", "ANKIDESK_REDIS_URL": "redis://x", "ANKIDESK_JWT_PRIVATE_KEY": testSeedB64(), "ANKIDESK_TURN_EXTERNAL_ADDR": "203.0.113.15:5349", "ANKIDESK_TURN_CONTROL_ADDR": "127.0.0.1:8081", "ANKIDESK_TURN_CONTROL_TOKEN": "test-only-token-not-a-real-secret-0000", "ANKIDESK_TRUSTED_PROXIES": "127.0.0.1/32"}
	if _, err := Load(env(base)); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct{ k, v string }{{"ANKIDESK_TURN_CONTROL_ADDR", ":8081"}, {"ANKIDESK_TURN_CONTROL_TOKEN", "short"}, {"ANKIDESK_TURN_EXTERNAL_ADDR", "example.com:5349"}, {"ANKIDESK_TRUSTED_PROXIES", "bad"}} {
		old := base[tc.k]
		base[tc.k] = tc.v
		if _, err := Load(env(base)); err == nil {
			t.Errorf("accepted %s", tc.k)
		}
		base[tc.k] = old
	}
}
