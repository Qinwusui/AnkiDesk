package device

import "testing"

func TestValidateDeviceInputs(t *testing.T) {
	if got, err := validateName("  Mac mini  "); err != nil || got != "Mac mini" {
		t.Fatalf("validateName = (%q, %v)", got, err)
	}
	if _, err := validateName("   "); err == nil {
		t.Fatal("empty name accepted")
	}
	for _, p := range []string{"macos", "windows", "linux", "android", "ios"} {
		if _, err := validatePlatform(p); err != nil {
			t.Errorf("validatePlatform(%q) failed: %v", p, err)
		}
	}
	if _, err := validatePlatform("plan9"); err == nil {
		t.Fatal("unknown platform accepted")
	}
	keyB64 := "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=" // 32 zero bytes
	if key, err := decodePublicKey(keyB64); err != nil || len(key) != 32 {
		t.Fatalf("decodePublicKey = (%d, %v)", len(key), err)
	}
	if _, err := decodePublicKey("AQID"); err == nil {
		t.Fatal("short key accepted")
	}
}

func TestConnectCodeGenerationAndNormalization(t *testing.T) {
	seen := map[string]bool{}
	for range 64 {
		code, err := GenerateConnectCode()
		if err != nil {
			t.Fatalf("GenerateConnectCode: %v", err)
		}
		if len(code) != 9 || code[0] == '0' {
			t.Fatalf("invalid generated code: %q", code)
		}
		norm, err := NormalizeConnectCode(code[:3] + " " + code[3:6] + "-" + code[6:])
		if err != nil || norm != code {
			t.Fatalf("NormalizeConnectCode(%q) = (%q, %v)", code, norm, err)
		}
		seen[code] = true
	}
	if len(seen) < 60 {
		t.Fatalf("unexpectedly low connect code entropy: %d/64 unique", len(seen))
	}
	for _, bad := range []string{"", "012345678", "12345678", "1234567890", "123-45a-789"} {
		if _, err := NormalizeConnectCode(bad); err == nil {
			t.Errorf("NormalizeConnectCode(%q) unexpectedly accepted", bad)
		}
	}
}
