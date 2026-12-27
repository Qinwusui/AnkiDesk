package account

import "testing"

func TestNormalizeEmail(t *testing.T) {
	got, err := normalizeEmail("  User@Example.com ")
	if err != nil || got != "User@Example.com" {
		t.Fatalf("got (%q, %v)", got, err)
	}
	for _, bad := range []string{"", "not-an-email", "Alice <a@b.c>", "a@b\nc", "a b@c.com"} {
		if _, err := normalizeEmail(bad); err == nil {
			t.Errorf("normalizeEmail(%q) succeeded, want error", bad)
		}
	}
}

func TestValidatePassword(t *testing.T) {
	if err := validatePassword("12345678"); err != nil {
		t.Fatalf("valid password failed: %v", err)
	}
	if err := validatePassword("short"); err == nil {
		t.Fatal("short password succeeded, want error")
	}
}

func TestNormalizeLocale(t *testing.T) {
	if got := normalizeLocale("zh-TW"); got != "zh-CN" {
		t.Errorf("got %q, want zh-CN", got)
	}
	if got := normalizeLocale("fr-FR"); got != "en" {
		t.Errorf("got %q, want en", got)
	}
}
