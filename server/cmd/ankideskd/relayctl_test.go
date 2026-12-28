package main

import (
	"bytes"
	"context"
	"errors"
	"io"
	"strings"
	"testing"

	"github.com/Qinwusui/AnkiDesk/server/internal/relaybudget"
)

const relayctlTestUUID = "12345678-1234-4234-8234-123456789abc"

func TestRelayctlParse(t *testing.T) {
	for _, action := range []string{"add", "remove", "grant", "revoke"} {
		group := "allow"
		if action == "grant" || action == "revoke" {
			group = "emergency"
		}
		for _, flags := range [][]string{{"--reason", "operator's $(id); incident", "--confirm"}, {"--confirm", "--reason", "incident"}} {
			r, err := parseRelayctl(append([]string{group, action, relayctlTestUUID}, flags...))
			if err != nil || r.action != action || r.user != relayctlTestUUID || r.reason == "" {
				t.Fatalf("%s: %+v %v", action, r, err)
			}
		}
	}
	if _, err := parseRelayctl([]string{"allow", "list"}); err != nil {
		t.Fatal(err)
	}
	for _, args := range [][]string{
		nil, {"list"}, {"allow", "list", "--confirm"}, {"allow", "grant", relayctlTestUUID},
		{"emergency", "add", relayctlTestUUID}, {"allow", "add", "user@example.com", "--confirm", "--reason", "x"},
		{"allow", "add", strings.ReplaceAll(relayctlTestUUID, "-", ""), "--confirm", "--reason", "x"},
		{"allow", "add", "00000000-0000-0000-0000-000000000000", "--confirm", "--reason", "x"},
		{"allow", "add", relayctlTestUUID, "--reason", "x"},
		{"allow", "add", relayctlTestUUID, "--confirm"},
		{"allow", "add", relayctlTestUUID, "--confirm", "--reason", " "},
		{"allow", "add", relayctlTestUUID, "--confirm", "--reason", "x\ny"},
		{"allow", "add", relayctlTestUUID, "--confirm", "--reason", strings.Repeat("x", 513)},
		{"allow", "add", relayctlTestUUID, "--confirm", "--reason", "x", "--actor", "root"},
		{"allow", "add", relayctlTestUUID, "--confirm", "--confirm", "--reason", "x"},
		{"allow", "add", relayctlTestUUID, "--confirm", "--reason", "x", "--reason", "y"},
	} {
		if _, err := parseRelayctl(args); err == nil {
			t.Fatalf("accepted %q", args)
		}
	}
}

func TestRelayctlConfigurationDoesNotExposeSecrets(t *testing.T) {
	base := map[string]string{"ANKIDESK_RELAYCTL_ACTOR": "wusui", "ANKIDESK_CF_ACCOUNT_ID": strings.Repeat("a", 32), "ANKIDESK_CF_BILLING_ANCHOR": "2026-12-01T00:00Z", "ANKIDESK_DATABASE_URL": "postgres://invalid:super-secret@%"}
	for _, key := range []string{"ANKIDESK_RELAYCTL_ACTOR", "ANKIDESK_CF_ACCOUNT_ID", "ANKIDESK_CF_BILLING_ANCHOR", "ANKIDESK_DATABASE_URL", ""} {
		env := func(k string) string {
			if strings.Contains(k, "TOKEN") {
				t.Fatal("must not read Cloudflare tokens")
			}
			if k == key {
				return ""
			}
			return base[k]
		}
		var out bytes.Buffer
		err := relayctl(context.Background(), []string{"allow", "list"}, env, &out)
		if err == nil || strings.Contains(err.Error(), "super-secret") || out.Len() != 0 {
			t.Fatalf("%s: %v %s", key, err, out.String())
		}
	}
	for _, anchor := range []string{"2026-12-1T00:00Z", "2026-12-01T00:00:00Z", "2026-12-01T00:00+00:00"} {
		env := func(k string) string {
			if k == "ANKIDESK_CF_BILLING_ANCHOR" {
				return anchor
			}
			return base[k]
		}
		if err := relayctl(context.Background(), []string{"allow", "list"}, env, io.Discard); err == nil || !strings.Contains(err.Error(), "BILLING_ANCHOR") {
			t.Fatalf("accepted %s: %v", anchor, err)
		}
	}
	// Invalid commands fail before any environment access or database connection.
	if err := relayctl(context.Background(), nil, func(string) string { t.Fatal("unexpected environment access"); return "" }, io.Discard); err == nil {
		t.Fatal("missing validation")
	}
}

type relayctlFakeStore struct {
	calls                       int
	actor, action, user, reason string
	err                         error
}

func (f *relayctlFakeStore) Admin(_ context.Context, actor, action, user, reason string) error {
	f.calls++
	f.actor, f.action, f.user, f.reason = actor, action, user, reason
	return f.err
}
func (f *relayctlFakeStore) List(context.Context) ([]relaybudget.Entry, error) {
	f.calls++
	return nil, f.err
}

type relayctlBrokenWriter struct{}

func (relayctlBrokenWriter) Write([]byte) (int, error) { return 0, errors.New("private writer detail") }

func TestRelayctlExecution(t *testing.T) {
	for _, action := range []string{"list", "add", "remove", "grant", "revoke"} {
		f := &relayctlFakeStore{}
		var out bytes.Buffer
		r := relayctlRequest{action: action, user: relayctlTestUUID, reason: "private reason"}
		if err := executeRelayctl(context.Background(), r, "remote-user", f, &out); err != nil {
			t.Fatal(err)
		}
		if f.calls != 1 {
			t.Fatal("unexpected store calls")
		}
		if action == "list" {
			if out.String() != "[]\n" {
				t.Fatal(out.String())
			}
		} else {
			if f.actor != "remote-user" || f.action != action || f.user != r.user || f.reason != r.reason {
				t.Fatalf("wrong audit inputs: %+v", f)
			}
			if strings.Contains(out.String(), r.reason) || !strings.Contains(out.String(), `"result":"ok"`) {
				t.Fatal(out.String())
			}
		}
		f.err = errors.New("postgres://user:super-secret@internal; private reason")
		out.Reset()
		err := executeRelayctl(context.Background(), r, "remote-user", f, &out)
		if err == nil || strings.Contains(err.Error(), "super-secret") || out.Len() != 0 {
			t.Fatalf("unsafe failure: %v %s", err, out.String())
		}
		f.err = nil
		if err := executeRelayctl(context.Background(), r, "remote-user", f, relayctlBrokenWriter{}); err == nil || strings.Contains(err.Error(), "private writer") {
			t.Fatalf("unsafe writer failure: %v", err)
		}
	}
}

func TestRelayctlRejectsForgedActorAndInvalidReason(t *testing.T) {
	for _, actor := range []string{"", "user\nroot", "$(id)", "root;id", " user", strings.Repeat("x", 65)} {
		err := relayctl(context.Background(), []string{"allow", "list"}, func(k string) string {
			if k != "ANKIDESK_RELAYCTL_ACTOR" {
				t.Fatal("invalid actor reached configuration")
			}
			return actor
		}, io.Discard)
		if err == nil {
			t.Fatalf("accepted actor %q", actor)
		}
	}
	for _, reason := range []string{string([]byte{0xff}), "x\x00y", "x\x1by", strings.Repeat("界", 171)} {
		if relayctlValidReason(reason) {
			t.Fatalf("accepted invalid reason %q", reason)
		}
	}
	if !relayctlValidReason("事件 123: operator's request") {
		t.Fatal("rejected UTF-8 reason")
	}
}
