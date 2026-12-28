// Package turnusage reads account-wide Cloudflare Realtime TURN usage.
package turnusage

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"net/http"
	"strings"
	"time"
	"unicode/utf8"
)

// ErrNoData means the API returned no usage groups. It does not establish zero
// usage: the caller must treat the observation as unavailable.
var ErrNoData = errors.New("Cloudflare TURN analytics returned no data")

const maxResponseBytes = 512 << 10

// A single undimensioned sum underreported some windows in production even
// with a large limit. Aggregate minute buckets across all keys instead. A day
// has at most 1440 distinct minutes, well below the verified page size.
const egressQuery = `query TurnEgress($accountID: string!, $start: Time!, $end: Time!) {
 viewer {
  accounts(filter: {accountTag: $accountID}) {
   callsTurnUsageAdaptiveGroups(limit: 10000, filter: {datetimeMinute_geq: $start, datetimeMinute_lt: $end}) {
    dimensions { datetimeMinute }
    sum { egressBytes }
   }
  }
 }
}`

// Cloudflare is a read-only analytics client. Its credentials are independent
// of the TURN credential-issuing token. Use an Account Analytics read token.
type Cloudflare struct {
	accountID string
	token     string
	endpoint  string
	client    *http.Client
}

// NewCloudflare constructs a read-only account analytics client.
func NewCloudflare(accountID, token string) (*Cloudflare, error) {
	if len(accountID) != 32 || strings.Trim(accountID, "0123456789abcdefABCDEF") != "" || token == "" {
		return nil, errors.New("invalid Cloudflare analytics configuration")
	}
	for _, b := range []byte(token) {
		if b < 0x21 || b > 0x7e {
			return nil, errors.New("invalid Cloudflare analytics configuration")
		}
	}
	return &Cloudflare{
		accountID: accountID,
		token:     token,
		endpoint:  "https://api.cloudflare.com/client/v4/graphql",
		client: &http.Client{
			Timeout:       10 * time.Second,
			CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
		},
	}, nil
}

// Egress returns only sum.egressBytes for the UTC, minute-aligned interval
// [start,end), of positive duration at most 24 hours. Splitting, billing cycles,
// data freshness and reconciliation belong to the caller. An explicit aggregate
// of zero is valid; an empty groups array is ErrNoData. Success cannot establish
// that Cloudflare has finished ingesting usage for this interval.
func (c *Cloudflare) Egress(ctx context.Context, start, end time.Time) (int64, error) {
	if c == nil || c.client == nil || ctx == nil || !validBoundary(start) || !validBoundary(end) ||
		!start.Before(end) || end.Sub(start) > 24*time.Hour {
		return 0, errors.New("invalid Cloudflare analytics range or client")
	}
	body, err := json.Marshal(struct {
		Query     string            `json:"query"`
		Variables map[string]string `json:"variables"`
	}{egressQuery, map[string]string{
		"accountID": c.accountID,
		"start":     start.UTC().Format(time.RFC3339),
		"end":       end.UTC().Format(time.RFC3339),
	}})
	if err != nil {
		return 0, errors.New("invalid Cloudflare analytics request")
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, c.endpoint, bytes.NewReader(body))
	if err != nil {
		return 0, errors.New("invalid Cloudflare analytics request")
	}
	req.Header.Set("Authorization", "Bearer "+c.token)
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("Accept", "application/json")
	resp, err := c.client.Do(req)
	if err != nil {
		// Never wrap a transport error: it can contain URLs, headers or credentials.
		return 0, errors.New("Cloudflare analytics request failed or timed out")
	}
	defer func() { _ = resp.Body.Close() }()
	if resp.StatusCode != http.StatusOK {
		return 0, fmt.Errorf("Cloudflare analytics returned HTTP %d", resp.StatusCode)
	}
	data, err := io.ReadAll(io.LimitReader(resp.Body, maxResponseBytes+1))
	if err != nil || len(data) > maxResponseBytes || !utf8.Valid(data) || !unambiguousJSON(data) {
		return 0, errors.New("invalid Cloudflare analytics response")
	}
	var result struct {
		Data *struct {
			Viewer *struct {
				Accounts []*struct {
					AccountTag json.RawMessage `json:"accountTag"`
					Groups     []*struct {
						Dimensions struct {
							Minute time.Time `json:"datetimeMinute"`
						} `json:"dimensions"`
						Sum *struct {
							EgressBytes *int64 `json:"egressBytes"`
						} `json:"sum"`
					} `json:"callsTurnUsageAdaptiveGroups"`
				} `json:"accounts"`
			} `json:"viewer"`
		} `json:"data"`
		Errors     json.RawMessage            `json:"errors"`
		Extensions map[string]json.RawMessage `json:"extensions"`
	}
	decoder := json.NewDecoder(bytes.NewReader(data))
	decoder.DisallowUnknownFields()
	if decoder.Decode(&result) != nil {
		return 0, errors.New("invalid Cloudflare analytics response")
	}
	if len(result.Errors) != 0 && !bytes.Equal(bytes.TrimSpace(result.Errors), []byte("null")) {
		var graphqlErrors []json.RawMessage
		if json.Unmarshal(result.Errors, &graphqlErrors) != nil || len(graphqlErrors) != 0 {
			return 0, errors.New("Cloudflare analytics GraphQL failure")
		}
	}
	if result.Data == nil || result.Data.Viewer == nil || len(result.Data.Viewer.Accounts) != 1 {
		return 0, errors.New("missing or ambiguous Cloudflare analytics account")
	}
	account := result.Data.Viewer.Accounts[0]
	// The account is selected by the mandatory filter, not a TURN dimension.
	// Do not require a non-documented field in Cloudflare's response.
	var echoedID string
	if account == nil || account.Groups == nil || (account.AccountTag != nil && (json.Unmarshal(account.AccountTag, &echoedID) != nil || echoedID != c.accountID)) {
		return 0, errors.New("missing or mismatched Cloudflare analytics account data")
	}
	if len(account.Groups) == 0 {
		return 0, ErrNoData
	}
	if len(account.Groups) > int(end.Sub(start)/time.Minute) {
		return 0, errors.New("too many TURN usage buckets")
	}
	var total int64
	seen := make(map[int64]bool, len(account.Groups))
	for _, group := range account.Groups {
		if group == nil || group.Sum == nil || group.Sum.EgressBytes == nil {
			return 0, errors.New("missing TURN usage aggregate")
		}
		minute := group.Dimensions.Minute
		if !validBoundary(minute) || minute.Before(start) || !minute.Before(end) || seen[minute.Unix()] {
			return 0, errors.New("duplicate or invalid TURN usage minute")
		}
		seen[minute.Unix()] = true
		n := *group.Sum.EgressBytes
		if n < 0 || n > math.MaxInt64-total {
			return 0, errors.New("invalid Cloudflare analytics egress aggregate")
		}
		total += n
	}
	return total, nil
}

func validBoundary(t time.Time) bool {
	_, offset := t.Zone()
	return !t.IsZero() && t.Year() >= 1 && t.Year() <= 9999 && offset == 0 && t.Second() == 0 && t.Nanosecond() == 0
}

// encoding/json otherwise silently accepts duplicate object members. Reject
// them (including case variants), malformed JSON and trailing values before
// decoding the response into typed, required fields. Numbers stay exact.
func unambiguousJSON(data []byte) bool {
	d := json.NewDecoder(bytes.NewReader(data))
	d.UseNumber()
	var value func() bool
	value = func() bool {
		token, err := d.Token()
		if err != nil {
			return false
		}
		delim, ok := token.(json.Delim)
		if !ok {
			return true
		}
		switch delim {
		case '{':
			seen := make(map[string]bool)
			for d.More() {
				key, err := d.Token()
				name, ok := key.(string)
				name = strings.ToLower(name)
				if err != nil || !ok || seen[name] {
					return false
				}
				seen[name] = true
				if !value() {
					return false
				}
			}
		case '[':
			for d.More() {
				if !value() {
					return false
				}
			}
		default:
			return false
		}
		end, err := d.Token()
		return err == nil && ((delim == '{' && end == json.Delim('}')) || (delim == '[' && end == json.Delim(']')))
	}
	if !value() {
		return false
	}
	_, err := d.Token()
	return err == io.EOF
}
