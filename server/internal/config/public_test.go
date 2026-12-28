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

func TestCloudflareTURNExclusive(t *testing.T) {
	base := map[string]string{"ANKIDESK_DATABASE_URL": "postgres://x", "ANKIDESK_REDIS_URL": "redis://x", "ANKIDESK_JWT_PRIVATE_KEY": testSeedB64(),
		"ANKIDESK_TURN_ADDR": "off", "ANKIDESK_TURN_PROVIDER": "cloudflare", "ANKIDESK_CF_TURN_KEY_ID": "example-key", "ANKIDESK_CF_TURN_API_TOKEN": "secret"}
	if _, err := Load(env(base)); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct{ k, v string }{
		{"ANKIDESK_CF_TURN_KEY_ID", ""}, {"ANKIDESK_CF_TURN_API_TOKEN", ""}, {"ANKIDESK_TURN_PROVIDER", ""}, {"ANKIDESK_TURN_PROVIDER", "typo"},
		{"ANKIDESK_TURN_ADDR", ":5349"}, {"ANKIDESK_TURN_CONTROL_ADDR", "127.0.0.1:8081"}, {"ANKIDESK_TURN_EXTERNAL_ADDR", "203.0.113.15:5349"}, {"ANKIDESK_TURN_TLS_ORIGIN", "example.org:8443"},
	} {
		old := base[tc.k]
		base[tc.k] = tc.v
		if _, err := Load(env(base)); err == nil {
			t.Errorf("accepted %s", tc.k)
		}
		base[tc.k] = old
	}
}

func TestRelayEnforcementRequiresMatchingMonitorConfiguration(t *testing.T) {
	vars := map[string]string{"ANKIDESK_DATABASE_URL": "postgres://x", "ANKIDESK_REDIS_URL": "redis://x", "ANKIDESK_JWT_PRIVATE_KEY": testSeedB64(), "ANKIDESK_TURN_PROVIDER": "cloudflare", "ANKIDESK_CF_TURN_KEY_ID": "key", "ANKIDESK_CF_TURN_API_TOKEN": "secret", "ANKIDESK_TURN_ADDR": "off"}
	cfg, err := Load(env(vars))
	if err != nil || cfg.RelayAccount != "" {
		t.Fatal("must default to direct-only")
	}
	vars["ANKIDESK_RELAY_POLICY"] = "enforce"
	vars["ANKIDESK_CF_ACCOUNT_ID"] = "0123456789ABCDEF0123456789ABCDEF"
	vars["ANKIDESK_CF_BILLING_ANCHOR"] = "2026-12-27T02:25Z"
	cfg, err = Load(env(vars))
	if err != nil || cfg.RelayAccount != "0123456789abcdef0123456789abcdef" || cfg.RelayAnchor.Day() != 27 {
		t.Fatal("enforcement not configured", err)
	}
	for k, v := range map[string]string{"ANKIDESK_RELAY_POLICY": "enforc", "ANKIDESK_CF_ACCOUNT_ID": "bad", "ANKIDESK_CF_BILLING_ANCHOR": "", "ANKIDESK_TURN_PROVIDER": ""} {
		old := vars[k]
		vars[k] = v
		if _, err := Load(env(vars)); err == nil {
			t.Fatal("accepted", k)
		}
		vars[k] = old
	}
}
