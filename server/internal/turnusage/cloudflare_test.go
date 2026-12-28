package turnusage

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"net/http"
	"net/http/httptest"
	"strconv"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

const testAccount = "0123456789abcdef0123456789abcdef"
const testToken = "test-secret-never-echo"

var testStart = time.Date(2026, 12, 28, 0, 0, 0, 0, time.UTC)

func accountResponse(account, groups string) string {
	return `{"data":{"viewer":{"accounts":[{"accountTag":"` + account + `","callsTurnUsageAdaptiveGroups":` + groups + `}]}},"errors":null}`
}

func aggregateResponse(value string) string {
	return minuteResponse(testStart, value)
}
func minuteResponse(at time.Time, value string) string {
	return accountResponse(testAccount, `[{"dimensions":{"datetimeMinute":"`+at.UTC().Format(time.RFC3339)+`"},"sum":{"egressBytes":`+value+`}}]`)
}

func testClient(t *testing.T, handler http.HandlerFunc) *Cloudflare {
	t.Helper()
	s := httptest.NewServer(handler)
	t.Cleanup(s.Close)
	c, err := NewCloudflare(testAccount, testToken)
	if err != nil {
		t.Fatal(err)
	}
	c.endpoint = s.URL
	return c
}

func TestNewCloudflare(t *testing.T) {
	c, err := NewCloudflare(testAccount, testToken)
	if err != nil {
		t.Fatal(err)
	}
	if c.endpoint != "https://api.cloudflare.com/client/v4/graphql" || c.client.Timeout <= 0 || c.client.Timeout > 30*time.Second || c.client.CheckRedirect == nil || c.client.Jar != nil {
		t.Fatal("missing bounded, redirect-free analytics client configuration")
	}
	for _, tt := range []struct{ account, token string }{
		{"", testToken}, {"account", testToken}, {strings.Repeat("a", 33), testToken},
		{strings.Repeat("g", 32), testToken}, {testAccount, ""}, {testAccount, "secret\r\ninjection"},
		{testAccount, "has space"}, {testAccount, "tab\there"}, {testAccount, "nul\x00"},
		{testAccount, "del\x7f"}, {testAccount, "非ASCII"},
	} {
		if _, err := NewCloudflare(tt.account, tt.token); err == nil {
			t.Error("accepted invalid configuration")
		}
	}
}

func TestEgressRequestAndBoundaries(t *testing.T) {
	// These simulated key totals are already summed by Cloudflare; the query
	// must request per-minute account aggregates, never a key/username breakdown.
	const keyA, keyB int64 = 9007199254740993, 17
	const want = keyA + keyB
	for _, duration := range []time.Duration{time.Minute, 24 * time.Hour} {
		t.Run(duration.String(), func(t *testing.T) {
			var requests atomic.Int32
			c := testClient(t, func(w http.ResponseWriter, r *http.Request) {
				requests.Add(1)
				if r.Method != http.MethodPost || r.URL.Path != "/" || r.URL.RawQuery != "" {
					t.Error("unexpected request target/method")
				}
				if r.Header.Get("Authorization") != "Bearer "+testToken || r.Header.Get("Content-Type") != "application/json" || r.Header.Get("Accept") != "application/json" {
					t.Error("incorrect request headers")
				}
				var payload struct {
					Query     string            `json:"query"`
					Variables map[string]string `json:"variables"`
				}
				d := json.NewDecoder(r.Body)
				d.DisallowUnknownFields()
				if err := d.Decode(&payload); err != nil {
					t.Error("invalid request JSON")
					w.WriteHeader(400)
					return
				}
				expectedQuery := `query TurnEgress($accountID: string!, $start: Time!, $end: Time!) {
     viewer { accounts(filter: {accountTag: $accountID}) {
      callsTurnUsageAdaptiveGroups(limit: 10000, filter: {datetimeMinute_geq: $start, datetimeMinute_lt: $end}) {
       dimensions { datetimeMinute }
       sum { egressBytes }
      }
     } }
    }`
				if strings.Join(strings.Fields(payload.Query), " ") != strings.Join(strings.Fields(expectedQuery), " ") {
					t.Errorf("unexpected query: %s", payload.Query)
				}
				// Cross midnight and use adjacent half-open intervals, with no rounding.
				start := testStart.Add(-time.Minute).Add(time.Duration(requests.Load()-1) * duration)
				if len(payload.Variables) != 3 || payload.Variables["accountID"] != testAccount || payload.Variables["start"] != start.Format(time.RFC3339) || payload.Variables["end"] != start.Add(duration).Format(time.RFC3339) {
					t.Errorf("incorrect interval variables: %v", payload.Variables)
				}
				_, _ = io.WriteString(w, minuteResponse(start, strconv.FormatInt(want, 10)))
			})
			for i := 0; i < 2; i++ {
				start := testStart.Add(-time.Minute).Add(time.Duration(i) * duration)
				got, err := c.Egress(context.Background(), start, start.Add(duration))
				if err != nil || got != want {
					t.Fatalf("got %d, %v; want %d", got, err, want)
				}
			}
			if requests.Load() != 2 {
				t.Fatal("unexpected retry or omitted request")
			}
		})
	}
}

func TestEgressInvalidRanges(t *testing.T) {
	var requests atomic.Int32
	c := testClient(t, func(w http.ResponseWriter, _ *http.Request) { requests.Add(1); w.WriteHeader(500) })
	for _, tt := range []struct {
		name       string
		start, end time.Time
	}{
		{"zero start", time.Time{}, testStart}, {"zero end", testStart, time.Time{}},
		{"equal", testStart, testStart}, {"reversed", testStart, testStart.Add(-time.Minute)},
		{"over 24 hours", testStart, testStart.Add(24*time.Hour + time.Minute)},
		{"start seconds", testStart.Add(time.Second), testStart.Add(time.Minute)},
		{"end seconds", testStart, testStart.Add(time.Minute + time.Second)},
		{"start nanos", testStart.Add(time.Nanosecond), testStart.Add(time.Minute)},
		{"end nanos", testStart, testStart.Add(time.Minute + time.Nanosecond)},
		{"non UTC start", testStart.In(time.FixedZone("offset", 3600)), testStart.Add(time.Minute)},
		{"non UTC end", testStart, testStart.Add(time.Minute).In(time.FixedZone("offset", 3600))},
		{"invalid year", time.Date(0, 1, 1, 0, 0, 0, 0, time.UTC), time.Date(0, 1, 1, 0, 1, 0, 0, time.UTC)},
		{"end year out of range", time.Date(9999, 12, 31, 23, 59, 0, 0, time.UTC), time.Date(10000, 1, 1, 0, 0, 0, 0, time.UTC)},
	} {
		t.Run(tt.name, func(t *testing.T) {
			if got, err := c.Egress(context.Background(), tt.start, tt.end); err == nil || got != 0 {
				t.Fatalf("accepted invalid range: %d %v", got, err)
			}
		})
	}
	var nilClient *Cloudflare
	if _, err := nilClient.Egress(context.Background(), testStart, testStart.Add(time.Minute)); err == nil {
		t.Error("accepted nil client")
	}
	if requests.Load() != 0 {
		t.Fatal("invalid ranges reached network")
	}
}

func TestEgressResponses(t *testing.T) {
	good := aggregateResponse("123")
	for _, tt := range []struct {
		name, body   string
		want         int64
		noData, fail bool
	}{
		{name: "explicit zero", body: aggregateResponse("0")},
		{name: "exact above float precision", body: aggregateResponse("9007199254740993"), want: 9007199254740993},
		{name: "max int64", body: aggregateResponse("9223372036854775807"), want: math.MaxInt64},
		{name: "extensions", body: strings.TrimSuffix(good, "}") + `,"extensions":{"cost":1,"trace":{"id":"ignored"}}}`, want: 123},
		{name: "null extensions", body: strings.TrimSuffix(good, "}") + `,"extensions":null}`, want: 123},
		{name: "no errors member", body: strings.Replace(good, `,"errors":null`, "", 1), want: 123},
		{name: "empty errors", body: strings.Replace(good, `"errors":null`, `"errors":[]`, 1), want: 123},
		{name: "empty groups", body: accountResponse(testAccount, `[]`), noData: true},
		{name: "no body", body: "", fail: true}, {name: "empty object", body: `{}`, fail: true},
		{name: "null body", body: `null`, fail: true}, {name: "missing data", body: `{"errors":null}`, fail: true},
		{name: "null data", body: `{"data":null}`, fail: true},
		{name: "missing viewer", body: `{"data":{}}`, fail: true},
		{name: "null viewer", body: `{"data":{"viewer":null}}`, fail: true},
		{name: "missing accounts", body: `{"data":{"viewer":{}}}`, fail: true},
		{name: "null accounts", body: `{"data":{"viewer":{"accounts":null}}}`, fail: true},
		{name: "empty accounts", body: `{"data":{"viewer":{"accounts":[]}}}`, fail: true},
		{name: "null account", body: `{"data":{"viewer":{"accounts":[null]}}}`, fail: true},
		{name: "multiple accounts", body: strings.Replace(good, `}]}}`, `},{"accountTag":"`+testAccount+`","callsTurnUsageAdaptiveGroups":[]}]}}`, 1), fail: true},
		{name: "wrong account", body: accountResponse(strings.Repeat("a", 32), `[]`), fail: true},
		{name: "standard response without echoed filter", body: strings.Replace(good, `"accountTag":"`+testAccount+`",`, "", 1), want: 123},
		{name: "null account tag", body: strings.Replace(good, `"accountTag":"`+testAccount+`"`, `"accountTag":null`, 1), fail: true},
		{name: "missing groups", body: `{"data":{"viewer":{"accounts":[{}]}}}`, fail: true},
		{name: "null groups", body: accountResponse(testAccount, `null`), fail: true},
		{name: "null group", body: accountResponse(testAccount, `[null]`), fail: true},
		{name: "missing sum", body: accountResponse(testAccount, `[{}]`), fail: true},
		{name: "null sum", body: accountResponse(testAccount, `[{"sum":null}]`), fail: true},
		{name: "missing egress", body: accountResponse(testAccount, `[{"sum":{}}]`), fail: true},
		{name: "null egress", body: aggregateResponse(`null`), fail: true},
		{name: "negative", body: aggregateResponse(`-1`), fail: true},
		{name: "overflow", body: aggregateResponse(`9223372036854775808`), fail: true},
		{name: "uint64 max", body: aggregateResponse(`18446744073709551615`), fail: true},
		{name: "fraction", body: aggregateResponse(`1.5`), fail: true},
		{name: "float syntax", body: aggregateResponse(`123.0`), fail: true},
		{name: "exponent", body: aggregateResponse(`1e3`), fail: true},
		{name: "string", body: aggregateResponse(`"123"`), fail: true},
		{name: "boolean", body: aggregateResponse(`false`), fail: true},
		{name: "overflow exponent", body: aggregateResponse(`1e999`), fail: true},
		{name: "unexpected groups", body: accountResponse(testAccount, `[{"sum":{"egressBytes":1}},{"sum":{"egressBytes":2}}]`), fail: true},
		{name: "many groups", body: accountResponse(testAccount, `[{"sum":{"egressBytes":1}},{"sum":{"egressBytes":2}},{"sum":{"egressBytes":3}}]`), fail: true},
		{name: "partial GraphQL error", body: strings.Replace(good, `"errors":null`, `"errors":[{"message":"`+testToken+`"}]`, 1), fail: true},
		{name: "empty groups plus errors", body: strings.Replace(accountResponse(testAccount, `[]`), `"errors":null`, `"errors":[{}]`, 1), fail: true},
		{name: "error only", body: `{"errors":[{"message":"` + testToken + `"}]}`, fail: true},
		{name: "invalid errors", body: strings.Replace(good, `"errors":null`, `"errors":{}`, 1), fail: true},
		{name: "truncated JSON", body: good[:len(good)-2], fail: true},
		{name: "trailing JSON", body: good + `{}`, fail: true},
		{name: "trailing garbage", body: good + `secret`, fail: true},
		{name: "duplicate sum", body: strings.Replace(good, `"egressBytes":123`, `"egressBytes":999,"egressBytes":123`, 1), fail: true},
		{name: "case duplicate", body: strings.Replace(good, `"egressBytes":123`, `"EgressBytes":999,"egressBytes":123`, 1), fail: true},
		{name: "duplicate data", body: strings.TrimSuffix(good, "}") + `,"data":null}`, fail: true},
		{name: "invalid extensions", body: strings.TrimSuffix(good, "}") + `,"extensions":[]}`, fail: true},
		{name: "unexpected pagination", body: strings.Replace(good, `"errors":null`, `"errors":null,"hasMore":true`, 1), fail: true},
		{name: "oversized", body: good + strings.Repeat(" ", maxResponseBytes), fail: true},
		{name: "invalid UTF8", body: strings.TrimSuffix(good, "}") + ",\"extensions\":{\"trace\":\"\xff\"}}", fail: true},
	} {
		t.Run(tt.name, func(t *testing.T) {
			c := testClient(t, func(w http.ResponseWriter, _ *http.Request) { _, _ = io.WriteString(w, tt.body) })
			got, err := c.Egress(context.Background(), testStart, testStart.Add(time.Minute))
			if tt.noData {
				if !errors.Is(err, ErrNoData) || got != 0 {
					t.Fatalf("got %d %v, want ErrNoData", got, err)
				}
			} else if tt.fail {
				if err == nil || got != 0 || errors.Is(err, ErrNoData) {
					t.Fatalf("got %d %v, want unavailable response", got, err)
				}
			} else if err != nil || got != tt.want {
				t.Fatalf("got %d %v, want %d", got, err, tt.want)
			}
			if err != nil && strings.Contains(err.Error(), testToken) {
				t.Fatal("error leaked a secret")
			}
		})
	}
}

func TestEgressHTTPFailures(t *testing.T) {
	for _, status := range []int{201, 204, 301, 302, 307, 308, 400, 401, 403, 429, 500, 503} {
		t.Run(strconv.Itoa(status), func(t *testing.T) {
			var redirected atomic.Int32
			target := httptest.NewServer(http.HandlerFunc(func(_ http.ResponseWriter, _ *http.Request) { redirected.Add(1) }))
			defer target.Close()
			c := testClient(t, func(w http.ResponseWriter, _ *http.Request) {
				w.Header().Set("Location", target.URL+"/?secret="+testToken)
				w.WriteHeader(status)
				_, _ = io.WriteString(w, testToken+aggregateResponse("0"))
			})
			got, err := c.Egress(context.Background(), testStart, testStart.Add(time.Minute))
			if err == nil || got != 0 || !strings.Contains(err.Error(), strconv.Itoa(status)) || strings.Contains(err.Error(), testToken) {
				t.Fatalf("unexpected HTTP failure: %d %v", got, err)
			}
			if redirected.Load() != 0 {
				t.Fatal("followed redirect")
			}
		})
	}
}

type roundTripFunc func(*http.Request) (*http.Response, error)

func (f roundTripFunc) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }

func TestEgressTransportFailureSanitized(t *testing.T) {
	c, err := NewCloudflare(testAccount, testToken)
	if err != nil {
		t.Fatal(err)
	}
	c.client.Transport = roundTripFunc(func(*http.Request) (*http.Response, error) {
		return nil, fmt.Errorf("Authorization: Bearer %s https://secret.invalid/", testToken)
	})
	_, err = c.Egress(context.Background(), testStart, testStart.Add(time.Minute))
	if err == nil || strings.Contains(err.Error(), testToken) || strings.Contains(err.Error(), "secret.invalid") || errors.Unwrap(err) != nil {
		t.Fatal("unsafe transport error")
	}
}

func TestEgressDeadlineAndCancellation(t *testing.T) {
	for _, mode := range []string{"client timeout", "context deadline", "cancelled"} {
		t.Run(mode, func(t *testing.T) {
			release := make(chan struct{})
			c := testClient(t, func(_ http.ResponseWriter, r *http.Request) {
				select {
				case <-r.Context().Done():
				case <-release:
				}
			})
			defer close(release)
			ctx := context.Background()
			var cancel context.CancelFunc
			switch mode {
			case "client timeout":
				c.client.Timeout = 25 * time.Millisecond
			case "context deadline":
				ctx, cancel = context.WithTimeout(ctx, 25*time.Millisecond)
				defer cancel()
			case "cancelled":
				ctx, cancel = context.WithCancel(ctx)
				cancel()
			}
			got, err := c.Egress(ctx, testStart, testStart.Add(time.Minute))
			if err == nil || got != 0 {
				t.Fatalf("expected bounded request failure: %d %v", got, err)
			}
		})
	}
}

func TestEgressTruncatedHTTPBody(t *testing.T) {
	c := testClient(t, func(w http.ResponseWriter, _ *http.Request) {
		w.Header().Set("Content-Length", "10000")
		_, _ = io.WriteString(w, aggregateResponse("123"))
	})
	if got, err := c.Egress(context.Background(), testStart, testStart.Add(time.Minute)); err == nil || got != 0 {
		t.Fatalf("accepted truncated HTTP body: %d %v", got, err)
	}
}

func TestMinuteBuckets(t *testing.T) {
	const x = `{"dimensions":{"datetimeMinute":"2026-12-28T00:00:00Z"},"sum":{"egressBytes":200}}`
	const y = `{"dimensions":{"datetimeMinute":"2026-12-28T00:07:00Z"},"sum":{"egressBytes":9164}}`
	for _, tc := range []struct {
		name, second string
		ok           bool
	}{{"sparse and unordered", x, true}, {"duplicate", y, false}, {"before", strings.Replace(x, "28T", "27T", 1), false}, {"exclusive end", strings.Replace(x, "00:00:00Z", "00:08:00Z", 1), false}, {"overflow", strings.Replace(x, "200}", "9223372036854775807}", 1), false}} {
		t.Run(tc.name, func(t *testing.T) {
			c := testClient(t, func(w http.ResponseWriter, _ *http.Request) {
				_, _ = io.WriteString(w, accountResponse(testAccount, `[`+y+`,`+tc.second+`]`))
			})
			got, err := c.Egress(t.Context(), testStart, testStart.Add(8*time.Minute))
			if (err == nil) != tc.ok || tc.ok && got != 9364 {
				t.Fatal(got, err)
			}
		})
	}
}
