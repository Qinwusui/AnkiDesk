package main

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"regexp"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/Qinwusui/AnkiDesk/server/internal/relaybudget"
	"github.com/google/uuid"
	"github.com/jackc/pgx/v5/pgxpool"
)

const relayctlUsage = "usage: relayctl status | relayctl audit | relayctl allow list | relayctl allow add|remove UUID --reason TEXT --confirm | relayctl emergency grant|revoke UUID --reason TEXT --confirm"
const relayctlAnchorLayout = "2006-01-02T15:04Z"

var relayctlActorPattern = regexp.MustCompile(`^[a-zA-Z_][a-zA-Z0-9_.-]{0,63}\$?$`)

type relayctlRequest struct{ action, user, reason string }

type relayctlStore interface {
	Admin(context.Context, string, string, string, string) error
	List(context.Context) ([]relaybudget.Entry, error)
}

func parseRelayctl(args []string) (relayctlRequest, error) {
	var r relayctlRequest
	if len(args) == 1 && (args[0] == "status" || args[0] == "audit") {
		r.action = args[0]
		return r, nil
	}
	if len(args) == 2 && args[0] == "allow" && args[1] == "list" {
		r.action = "list"
		return r, nil
	}
	if len(args) < 3 {
		return r, errors.New(relayctlUsage)
	}
	allow := args[0] == "allow" && (args[1] == "add" || args[1] == "remove")
	emergency := args[0] == "emergency" && (args[1] == "grant" || args[1] == "revoke")
	if !allow && !emergency {
		return r, errors.New(relayctlUsage)
	}
	// Only the canonical hyphenated UUID form is accepted, never email/name lookup.
	id, err := uuid.Parse(args[2])
	if err != nil || len(args[2]) != 36 || !strings.EqualFold(id.String(), args[2]) || id == uuid.Nil {
		return r, errors.New("relayctl target must be a nonzero canonical UUID")
	}
	r.action, r.user = args[1], id.String()
	if len(args) != 6 {
		return r, errors.New(relayctlUsage)
	}
	switch {
	case args[3] == "--reason" && args[5] == "--confirm":
		r.reason = args[4]
	case args[3] == "--confirm" && args[4] == "--reason":
		r.reason = args[5]
	default:
		return r, errors.New(relayctlUsage)
	}
	if !relayctlValidReason(r.reason) {
		return r, errors.New("relayctl mutations require --confirm and --reason (1–512 UTF-8 bytes, nonblank, no control characters)")
	}
	return r, nil
}

func relayctlValidReason(reason string) bool {
	if len(reason) == 0 || len(reason) > 512 || !utf8.ValidString(reason) || strings.TrimSpace(reason) == "" {
		return false
	}
	for _, c := range reason {
		if unicode.IsControl(c) {
			return false
		}
	}
	return true
}

// relayctl runs inside the server container.
// ANKIDESK_RELAYCTL_ACTOR is supplied by the trusted SSH wrapper from remote id -un;
// it is never accepted as a CLI flag. Local/container administrators remain trusted.
// This command uses only PostgreSQL; no Cloudflare token or API access is needed.
func relayctl(ctx context.Context, args []string, getenv func(string) string, out io.Writer) error {
	r, err := parseRelayctl(args)
	if err != nil {
		return err
	}
	actor := getenv("ANKIDESK_RELAYCTL_ACTOR")
	if !relayctlActorPattern.MatchString(actor) {
		return errors.New("relayctl requires the SSH wrapper's remote operator identity")
	}
	account := getenv("ANKIDESK_CF_ACCOUNT_ID")
	if len(account) != 32 || strings.Trim(account, "0123456789abcdefABCDEF") != "" {
		return errors.New("invalid ANKIDESK_CF_ACCOUNT_ID")
	}
	rawAnchor := getenv("ANKIDESK_CF_BILLING_ANCHOR")
	anchor, err := time.Parse(relayctlAnchorLayout, rawAnchor)
	if err != nil || anchor.IsZero() || anchor.Format(relayctlAnchorLayout) != rawAnchor {
		return errors.New("ANKIDESK_CF_BILLING_ANCHOR must be a confirmed UTC boundary in YYYY-MM-DDTHH:MMZ format")
	}
	databaseURL := getenv("ANKIDESK_DATABASE_URL")
	if strings.TrimSpace(databaseURL) == "" {
		return errors.New("ANKIDESK_DATABASE_URL is required")
	}
	ctx, cancel := context.WithTimeout(ctx, 15*time.Second)
	defer cancel()
	pool, err := pgxpool.New(ctx, databaseURL)
	if err != nil {
		return errors.New("relayctl could not configure PostgreSQL")
	}
	defer pool.Close()
	ledger := relaybudget.New(pool, strings.ToLower(account), anchor)
	switch r.action {
	case "status":
		status, err := ledger.Status(ctx)
		if err != nil {
			return errors.New("relayctl status unavailable")
		}
		status.Usage.Enforcing = getenv("ANKIDESK_RELAY_POLICY") == "enforce"
		return json.NewEncoder(out).Encode(status)
	case "audit":
		events, err := ledger.Audit(ctx)
		if err != nil {
			return errors.New("relayctl audit unavailable")
		}
		return json.NewEncoder(out).Encode(events)
	}
	return executeRelayctl(ctx, r, actor, ledger, out)
}

func executeRelayctl(ctx context.Context, r relayctlRequest, actor string, store relayctlStore, out io.Writer) error {
	if r.action == "list" {
		entries, err := store.List(ctx)
		if err != nil {
			return errors.New("relayctl list failed; check private server diagnostics")
		}
		if entries == nil {
			entries = []relaybudget.Entry{}
		}
		if err := json.NewEncoder(out).Encode(entries); err != nil {
			return errors.New("relayctl could not write result")
		}
		return nil
	}
	if err := store.Admin(ctx, actor, r.action, r.user, r.reason); err != nil {
		return errors.New("relayctl mutation failed; check private audit records before retrying")
	}
	// Do not echo free-form reasons or driver errors to the terminal.
	if err := json.NewEncoder(out).Encode(map[string]string{"action": r.action, "user": r.user, "result": "ok"}); err != nil {
		return errors.New("relayctl mutation completed but could not write result; check audit records before retrying")
	}
	return nil
}
