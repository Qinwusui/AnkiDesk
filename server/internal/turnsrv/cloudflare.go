package turnsrv

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/cookiejar"
	"net/url"
	"slices"
	"strings"
	"time"

	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
)

const (
	cfSTUN = "stun:stun.cloudflare.com:3478"
	cfUDP  = "turn:turn.cloudflare.com:3478?transport=udp"
	cfTLS  = "turns:turn.cloudflare.com:443?transport=tcp"
)

// Cloudflare uses the TURN key's own API token, not a zone or account API key.
// Only the returned per-session credential ever crosses the signaling socket.
type Cloudflare struct {
	endpoint string
	token    string
	client   *http.Client
}

func NewCloudflare(keyID, token string) (*Cloudflare, error) {
	if keyID == "" || len(keyID) > 128 || strings.Trim(keyID, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != "" ||
		token == "" || strings.ContainsAny(token, " \r\n\t") {
		return nil, errors.New("invalid Cloudflare TURN key ID or API token")
	}
	jar, err := cookiejar.New(nil)
	if err != nil {
		return nil, err
	}
	return &Cloudflare{
		endpoint: "https://rtc.live.cloudflare.com/v1/turn/keys/" + keyID + "/credentials/",
		token:    token,
		client: &http.Client{
			Timeout:       5 * time.Second,
			Jar:           jar,
			CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
		},
	}, nil
}

// Do not propagate URLs, request headers, or Cloudflare error bodies to logs.
func (c *Cloudflare) post(ctx context.Context, path string, body io.Reader, result any) error {
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, c.endpoint+path, body)
	if err != nil {
		return errors.New("invalid TURN API request")
	}
	req.Header.Set("Authorization", "Bearer "+c.token)
	req.Header.Set("Content-Type", "application/json")
	resp, err := c.client.Do(req)
	if err != nil {
		return errors.New("Cloudflare TURN API unreachable or timed out")
	}
	defer func() { _ = resp.Body.Close() }()
	if result == nil && resp.StatusCode == http.StatusNoContent {
		return nil
	}
	if result == nil || resp.StatusCode != http.StatusCreated {
		return fmt.Errorf("Cloudflare TURN API returned HTTP %d", resp.StatusCode)
	}
	const limit = 16 << 10
	data, err := io.ReadAll(io.LimitReader(resp.Body, limit+1))
	if err != nil || len(data) > limit || json.Unmarshal(data, result) != nil {
		return errors.New("invalid Cloudflare TURN response")
	}
	return nil
}

// Issue returns STUN alone on failure so P2P can still work without silently
// sending any traffic through the old ECS relay. Direct file probes need no key.
func (c *Cloudflare) Issue(ctx context.Context, grant string, ttl time.Duration, directOnly bool) (*pb.IceServer, error) {
	ice := &pb.IceServer{Urls: []string{cfSTUN}}
	if directOnly {
		return ice, nil
	}
	var response struct {
		ICE []struct {
			URLs       []string `json:"urls"`
			Username   string   `json:"username"`
			Credential string   `json:"credential"`
		} `json:"iceServers"`
	}
	// Only the random ledger token is associated with a budgeted grant. Do
	// not send an internal account ID, raw session ID or renewal handle to CF.
	payload := struct {
		TTL        int64  `json:"ttl"`
		Identifier string `json:"customIdentifier,omitempty"`
	}{TTL: int64(ttl / time.Second)}
	if grant != "" {
		payload.Identifier = fmt.Sprintf("%x", sha256.Sum256([]byte(grant)))
	}
	data, err := json.Marshal(payload)
	if err != nil {
		return ice, errors.New("invalid TURN credential request")
	}
	body := bytes.NewReader(data)
	err = c.post(ctx, "generate-ice-servers", body, &response)
	if err != nil {
		return ice, err
	}
	// The native clients accept exactly one TLS bridge and no plain TCP
	// relay. Exclude alternate ports (including 53) and unrelated hosts.
	for _, s := range response.ICE {
		if s.Username != "" && s.Credential != "" && slices.Contains(s.URLs, cfUDP) && slices.Contains(s.URLs, cfTLS) {
			ice.Urls = append(ice.Urls, cfUDP, cfTLS)
			ice.Username, ice.Credential = s.Username, s.Credential
			return ice, nil
		}
	}
	return ice, errors.New("incomplete Cloudflare TURN credential or missing UDP/TLS endpoints")
}

func (c *Cloudflare) Revoke(ctx context.Context, username string) error {
	if username == "" || username == "." || username == ".." {
		return errors.New("invalid TURN username")
	}
	return c.post(ctx, url.PathEscape(username)+"/revoke", nil, nil)
}
