// Package config loads ankideskd settings from environment variables.
package config

import (
	"crypto/ed25519"
	"crypto/sha256"
	"encoding/base64"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/netip"
	"strconv"
	"strings"
	"time"
)

const (
	defaultTURNRelayMin = 52000
	defaultTURNRelayMax = 52040
	minTURNSecretBytes  = 16
)

// Config holds the runtime settings of ankideskd.
type Config struct {
	HTTPAddr                 string
	DatabaseURL              string
	RedisURL                 string
	JWTPrivateKey            ed25519.PrivateKey
	TURNAddr                 string
	TURNPublicIP             string
	TURNRelayMin             uint16
	TURNRelayMax             uint16
	TURNSecret               []byte
	TURNExternalAddr         string
	CloudflareTURNKeyID      string
	CloudflareTURNToken      string
	RelayAccount             string
	RelayAnchor              time.Time
	TURNTLSOrigin            string
	TURNControlAddr          string
	TURNControlToken         string
	TrustedProxies           []netip.Prefix
	TestTamperSDPFingerprint bool
	SMTPAddr                 string
	SMTPFrom                 string
	SMTPUser                 string
	SMTPPassword             string
	LogLevel                 slog.Level
	ShutdownTimeout          time.Duration
}

// Load reads the configuration through getenv, normally os.Getenv.
func Load(getenv func(string) string) (Config, error) {
	cfg := Config{
		HTTPAddr:                 strings.TrimSpace(getenv("ANKIDESK_HTTP_ADDR")),
		DatabaseURL:              getenv("ANKIDESK_DATABASE_URL"),
		RedisURL:                 getenv("ANKIDESK_REDIS_URL"),
		TURNAddr:                 strings.TrimSpace(getenv("ANKIDESK_TURN_ADDR")),
		TURNTLSOrigin:            strings.TrimSpace(getenv("ANKIDESK_TURN_TLS_ORIGIN")),
		TURNPublicIP:             strings.TrimSpace(getenv("ANKIDESK_TURN_PUBLIC_IP")),
		TestTamperSDPFingerprint: strings.TrimSpace(getenv("ANKIDESK_TEST_TAMPER_SDP_FINGERPRINT")) == "1",
		SMTPAddr:                 strings.TrimSpace(getenv("ANKIDESK_SMTP_ADDR")),
		SMTPFrom:                 strings.TrimSpace(getenv("ANKIDESK_SMTP_FROM")),
		SMTPUser:                 strings.TrimSpace(getenv("ANKIDESK_SMTP_USER")),
		SMTPPassword:             getenv("ANKIDESK_SMTP_PASSWORD"),
		LogLevel:                 slog.LevelInfo,
		ShutdownTimeout:          15 * time.Second,
	}
	if cfg.HTTPAddr == "" {
		cfg.HTTPAddr = ":8080"
	}
	if cfg.TURNAddr == "" {
		cfg.TURNAddr = ":3478"
	}

	jwtKeyRaw := strings.TrimSpace(getenv("ANKIDESK_JWT_PRIVATE_KEY"))
	var missing []string
	if cfg.DatabaseURL == "" {
		missing = append(missing, "ANKIDESK_DATABASE_URL")
	}
	if cfg.RedisURL == "" {
		missing = append(missing, "ANKIDESK_REDIS_URL")
	}
	if jwtKeyRaw == "" {
		missing = append(missing, "ANKIDESK_JWT_PRIVATE_KEY")
	}
	if len(missing) > 0 {
		return Config{}, fmt.Errorf("config: missing required environment variables: %s", strings.Join(missing, ", "))
	}

	seed, err := base64.StdEncoding.DecodeString(jwtKeyRaw)
	if err != nil || len(seed) != ed25519.SeedSize {
		return Config{}, errors.New("config: ANKIDESK_JWT_PRIVATE_KEY must be 32 random bytes encoded in base64")
	}
	cfg.JWTPrivateKey = ed25519.NewKeyFromSeed(seed)

	if err := loadTURNConfig(&cfg, getenv, seed); err != nil {
		return Config{}, err
	}
	if err := loadPublicConfig(&cfg, getenv); err != nil {
		return Config{}, err
	}

	if cfg.SMTPAddr != "" && cfg.SMTPFrom == "" {
		return Config{}, errors.New("config: ANKIDESK_SMTP_FROM is required when ANKIDESK_SMTP_ADDR is set")
	}

	if lv := getenv("ANKIDESK_LOG_LEVEL"); lv != "" {
		if err := cfg.LogLevel.UnmarshalText([]byte(lv)); err != nil {
			return Config{}, fmt.Errorf("config: ANKIDESK_LOG_LEVEL: %w", err)
		}
	}
	return cfg, nil
}

func loadTURNConfig(cfg *Config, getenv func(string) string, jwtSeed []byte) error {
	if cfg.TURNPublicIP == "" {
		cfg.TURNPublicIP = detectPublicIPv4()
	}
	rMin, err := parsePort(getenv("ANKIDESK_TURN_RELAY_MIN"), defaultTURNRelayMin, "ANKIDESK_TURN_RELAY_MIN")
	if err != nil {
		return err
	}
	rMax, err := parsePort(getenv("ANKIDESK_TURN_RELAY_MAX"), defaultTURNRelayMax, "ANKIDESK_TURN_RELAY_MAX")
	if err != nil {
		return err
	}
	if (rMin == 0) != (rMax == 0) || (rMin > 0 && rMax < rMin) {
		return errors.New("config: invalid ANKIDESK_TURN_RELAY_MIN/MAX range")
	}
	cfg.TURNRelayMin = rMin
	cfg.TURNRelayMax = rMax

	secretRaw := strings.TrimSpace(getenv("ANKIDESK_TURN_SECRET"))
	if secretRaw == "" {
		sum := sha256.Sum256(append([]byte("ankidesk-turn:"), jwtSeed...))
		cfg.TURNSecret = sum[:]
		return nil
	}
	secret, err := base64.StdEncoding.DecodeString(secretRaw)
	if err != nil || len(secret) < minTURNSecretBytes {
		return errors.New("config: ANKIDESK_TURN_SECRET must be base64 encoding at least 16 bytes")
	}
	cfg.TURNSecret = secret
	return nil
}

func parsePort(raw string, def uint16, name string) (uint16, error) {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return def, nil
	}
	v, err := strconv.ParseUint(trimmed, 10, 16)
	if err != nil {
		return 0, fmt.Errorf("config: %s: %w", name, err)
	}
	return uint16(v), nil
}

func detectPublicIPv4() string {
	ifaces, err := net.Interfaces()
	if err != nil {
		return "127.0.0.1"
	}
	for _, iface := range ifaces {
		if iface.Flags&net.FlagUp == 0 || iface.Flags&net.FlagLoopback != 0 {
			continue
		}
		if strings.HasPrefix(iface.Name, "docker") || strings.HasPrefix(iface.Name, "br-") || strings.HasPrefix(iface.Name, "veth") {
			continue
		}
		addrs, err := iface.Addrs()
		if err != nil {
			continue
		}
		for _, a := range addrs {
			ipNet, ok := a.(*net.IPNet)
			if !ok {
				continue
			}
			v4 := ipNet.IP.To4()
			if v4 != nil && !v4.IsLoopback() {
				return v4.String()
			}
		}
	}
	return "127.0.0.1"
}
