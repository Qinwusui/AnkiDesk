package config

import (
	"errors"
	"net"
	"net/netip"
	"strconv"
	"strings"
)

func loadPublicConfig(cfg *Config, getenv func(string) string) error {
	cfg.TURNExternalAddr = strings.TrimSpace(getenv("ANKIDESK_TURN_EXTERNAL_ADDR"))
	cfg.TURNControlAddr = strings.TrimSpace(getenv("ANKIDESK_TURN_CONTROL_ADDR"))
	cfg.TURNControlToken = strings.TrimSpace(getenv("ANKIDESK_TURN_CONTROL_TOKEN"))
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
