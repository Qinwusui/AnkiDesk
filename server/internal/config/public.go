package config

import (
	"errors"
	"net"
	"net/netip"
	"strconv"
	"strings"
	"time"
)

func loadPublicConfig(cfg *Config, getenv func(string) string) error {
	cfg.TURNExternalAddr = strings.TrimSpace(getenv("ANKIDESK_TURN_EXTERNAL_ADDR"))
	cfg.TURNControlAddr = strings.TrimSpace(getenv("ANKIDESK_TURN_CONTROL_ADDR"))
	cfg.TURNControlToken = strings.TrimSpace(getenv("ANKIDESK_TURN_CONTROL_TOKEN"))
	cfg.CloudflareTURNKeyID = strings.TrimSpace(getenv("ANKIDESK_CF_TURN_KEY_ID"))
	cfg.CloudflareTURNToken = strings.TrimSpace(getenv("ANKIDESK_CF_TURN_API_TOKEN"))
	switch strings.TrimSpace(getenv("ANKIDESK_TURN_PROVIDER")) {
	case "cloudflare":
		if cfg.CloudflareTURNKeyID == "" || cfg.CloudflareTURNToken == "" {
			return errors.New("Cloudflare TURN requires key ID and TURN API token")
		}
		if cfg.TURNAddr != "off" || cfg.TURNExternalAddr != "" || cfg.TURNTLSOrigin != "" || cfg.TURNControlAddr != "" || cfg.TURNControlToken != "" {
			return errors.New("Cloudflare TURN requires ANKIDESK_TURN_ADDR=off and no external relay, TLS origin or control settings")
		}
	case "":
		if cfg.CloudflareTURNKeyID != "" || cfg.CloudflareTURNToken != "" {
			return errors.New("Cloudflare TURN credentials require ANKIDESK_TURN_PROVIDER=cloudflare")
		}
	default:
		return errors.New("unknown ANKIDESK_TURN_PROVIDER")
	}
	// No unrestricted Cloudflare mode in this build. An unconfigured public
	// service can still signal direct sessions without issuing credentials.
	switch strings.TrimSpace(getenv("ANKIDESK_RELAY_POLICY")) {
	case "":
	case "enforce":
		if cfg.CloudflareTURNKeyID == "" {
			return errors.New("relay enforcement requires Cloudflare TURN")
		}
		cfg.RelayAccount = strings.ToLower(getenv("ANKIDESK_CF_ACCOUNT_ID"))
		if len(cfg.RelayAccount) != 32 || strings.Trim(cfg.RelayAccount, "0123456789abcdef") != "" {
			return errors.New("invalid relay account ID")
		}
		const format = "2006-01-02T15:04Z"
		raw := getenv("ANKIDESK_CF_BILLING_ANCHOR")
		anchor, err := time.Parse(format, raw)
		if err != nil || anchor.IsZero() || anchor.Format(format) != raw {
			return errors.New("invalid relay billing anchor (expected YYYY-MM-DDTHH:MMZ)")
		}
		cfg.RelayAnchor = anchor
	case "direct":
		if cfg.CloudflareTURNKeyID == "" {
			return errors.New("direct policy requires Cloudflare TURN")
		}
	default:
		return errors.New("invalid ANKIDESK_RELAY_POLICY")
	}
	if cfg.TURNControlAddr != "" {
		host, port, err := net.SplitHostPort(cfg.TURNControlAddr)
		ip, ipErr := netip.ParseAddr(host)
		p, portErr := strconv.ParseUint(port, 10, 16)
		if err != nil || ipErr != nil || !ip.IsLoopback() || portErr != nil || p == 0 || len(cfg.TURNControlToken) < 32 {
			return errors.New("TURN control requires a loopback IP:port and a token of at least 32 characters")
		}
	}
	if cfg.TURNExternalAddr != "" {
		host, port, err := net.SplitHostPort(cfg.TURNExternalAddr)
		ip, ipErr := netip.ParseAddr(host)
		p, portErr := strconv.ParseUint(port, 10, 16)
		if err != nil || ipErr != nil || !ip.Is4() || portErr != nil || p == 0 || cfg.TURNControlAddr == "" {
			return errors.New("external TURN requires IPv4:port and enabled authenticated session control")
		}
	}
	for _, raw := range strings.Split(getenv("ANKIDESK_TRUSTED_PROXIES"), ",") {
		if strings.TrimSpace(raw) == "" {
			continue
		}
		prefix, err := netip.ParsePrefix(strings.TrimSpace(raw))
		if err != nil {
			return errors.New("ANKIDESK_TRUSTED_PROXIES must contain IP prefixes")
		}
		cfg.TrustedProxies = append(cfg.TrustedProxies, prefix.Masked())
	}
	return nil
}
