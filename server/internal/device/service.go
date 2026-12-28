// Package device manages authenticated device registration, listing, presence, and revocation.
package device

import (
	"context"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"math/big"
	"net/netip"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgtype"
	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/presence"
	"github.com/Qinwusui/AnkiDesk/server/internal/store/db"
)

const (
	// PresenceTTL matches the 45-second server TTL for 15-second client heartbeats.
	PresenceTTL         = 45 * time.Second
	maxNameRunes        = 64
	publicKeyBytes      = 32
	connectCodeAttempts = 5
	connectCodeDigits   = 9
)

// ErrNotFound reports a missing or non-owned device.
var ErrNotFound = errors.New("device: not found")

// InputError reports an invalid device registration field.
type InputError struct {
	Field   string
	Message string
}

func (e *InputError) Error() string { return "device: " + e.Field + ": " + e.Message }

// View is the public representation of a user's device.
type View struct {
	ID               string     `json:"id"`
	Name             string     `json:"name"`
	Platform         string     `json:"platform"`
	Online           bool       `json:"online"`
	LastSeenAt       *time.Time `json:"last_seen_at,omitempty"`
	ConnectCode      string     `json:"connect_code,omitempty"`
	AllowCodeConnect bool       `json:"allow_code_connect"`
}

// Record holds active device identity fields used by signaling authentication.
type Record struct {
	ID               string
	UserID           string
	Name             string
	Platform         string
	PublicKey        []byte
	ConnectCode      string
	AllowCodeConnect bool
}

// RegisterInput specifies a device to register or refresh for an account.
type RegisterInput struct {
	Name      string
	Platform  string
	PublicKey string
	IP        netip.Addr
}

// Service manages device records and online presence.
type Service struct {
	pool     *pgxpool.Pool
	q        *db.Queries
	presence presence.Store
	log      *slog.Logger
	onChange func(userID, revokedDeviceID string)
}

// New creates a device Service.
func New(pool *pgxpool.Pool, pres presence.Store, logger *slog.Logger) *Service {
	if logger == nil {
		logger = slog.Default()
	}
	return &Service{pool: pool, q: db.New(pool), presence: pres, log: logger}
}

// SetOnChange registers a callback invoked after a device is registered or revoked.
func (s *Service) SetOnChange(fn func(userID, revokedDeviceID string)) {
	s.onChange = fn
}

// Register registers a device for userID (or refreshes an active device with the same public key)
// and marks it online.
func (s *Service) Register(ctx context.Context, userID string, in RegisterInput) (View, error) {
	uid, err := parseUUID(userID)
	if err != nil {
		return View{}, fmt.Errorf("device: invalid user id: %w", err)
	}
	name, err := validateName(in.Name)
	if err != nil {
		return View{}, err
	}
	platform, err := validatePlatform(in.Platform)
	if err != nil {
		return View{}, err
	}
	pubKey, err := decodePublicKey(in.PublicKey)
	if err != nil {
		return View{}, err
	}

	existing, err := s.q.GetActiveDeviceByPublicKey(ctx, db.GetActiveDeviceByPublicKeyParams{
		UserID:    uid,
		PublicKey: pubKey,
	})
	var row db.Device
	switch {
	case err == nil:
		row, err = s.q.UpdateDeviceSeen(ctx, db.UpdateDeviceSeenParams{ID: existing.ID, UserID: uid, Name: name})
		if err != nil {
			return View{}, fmt.Errorf("device: updating existing device: %w", err)
		}
		if row.ConnectCode == nil || strings.TrimSpace(*row.ConnectCode) == "" {
			row, err = s.assignConnectCode(ctx, uid, row.ID)
			if err != nil {
				return View{}, err
			}
		}
	case errors.Is(err, pgx.ErrNoRows):
		created, createErr := s.createWithConnectCode(ctx, uid, name, platform, pubKey)
		if createErr != nil {
			return View{}, createErr
		}
		row, err = s.q.UpdateDeviceSeen(ctx, db.UpdateDeviceSeenParams{ID: created.ID, UserID: uid, Name: name})
		if err != nil {
			return View{}, fmt.Errorf("device: recording initial seen timestamp: %w", err)
		}
	default:
		return View{}, fmt.Errorf("device: looking up device by public key: %w", err)
	}

	if err := s.Heartbeat(ctx, uid.String(), row.ID.String()); err != nil {
		return View{}, err
	}
	s.audit(ctx, uid, row.ID, "device_registered", in.IP)
	if s.onChange != nil {
		s.onChange(uid.String(), "")
	}
	return toView(row, true), nil
}

// LookupActiveForUser returns active device identity fields if deviceID belongs to userID and is not revoked.
func (s *Service) LookupActiveForUser(ctx context.Context, userID, deviceID string) (Record, error) {
	uid, did, err := parseUserAndDevice(userID, deviceID)
	if err != nil {
		return Record{}, ErrNotFound
	}
	dev, err := s.q.GetDeviceForUser(ctx, db.GetDeviceForUserParams{ID: did, UserID: uid})
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && dev.RevokedAt.Valid) {
		return Record{}, ErrNotFound
	}
	if err != nil {
		return Record{}, fmt.Errorf("device: loading active device: %w", err)
	}
	return toRecord(dev), nil
}

// LookupActiveByConnectCode returns active device identity fields matching a normalized 9-digit connect code.
func (s *Service) LookupActiveByConnectCode(ctx context.Context, rawCode string) (Record, error) {
	code, err := NormalizeConnectCode(rawCode)
	if err != nil {
		return Record{}, ErrNotFound
	}
	dev, err := s.q.GetActiveDeviceByConnectCode(ctx, &code)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && dev.RevokedAt.Valid) {
		return Record{}, ErrNotFound
	}
	if err != nil {
		return Record{}, fmt.Errorf("device: loading device by connect code: %w", err)
	}
	return toRecord(dev), nil
}

// LookupActiveByID returns active device identity fields regardless of owner (used for active cross-account transfer checks).
func (s *Service) LookupActiveByID(ctx context.Context, deviceID string) (Record, error) {
	did, err := parseUUID(deviceID)
	if err != nil {
		return Record{}, ErrNotFound
	}
	dev, err := s.q.GetActiveDeviceByID(ctx, did)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && dev.RevokedAt.Valid) {
		return Record{}, ErrNotFound
	}
	if err != nil {
		return Record{}, fmt.Errorf("device: loading active device by id: %w", err)
	}
	return toRecord(dev), nil
}

// RotateConnectCode assigns a fresh random 9-digit connect code to the owned active device.
func (s *Service) RotateConnectCode(ctx context.Context, userID, deviceID string, ip netip.Addr) (View, error) {
	uid, did, err := parseUserAndDevice(userID, deviceID)
	if err != nil {
		return View{}, ErrNotFound
	}
	row, err := s.assignConnectCode(ctx, uid, did)
	if err != nil {
		return View{}, err
	}
	onlineMap, err := s.presence.OnlineSet(ctx, []string{row.ID.String()})
	if err != nil {
		return View{}, err
	}
	s.audit(ctx, uid, did, "device_connect_code_rotated", ip)
	if s.onChange != nil {
		s.onChange(uid.String(), "")
	}
	return toView(row, onlineMap[row.ID.String()]), nil
}

// SetAllowCodeConnect enables or disables cross-account connect-code access for the owned active device.
func (s *Service) SetAllowCodeConnect(ctx context.Context, userID, deviceID string, allow bool, ip netip.Addr) (View, error) {
	uid, did, err := parseUserAndDevice(userID, deviceID)
	if err != nil {
		return View{}, ErrNotFound
	}
	row, err := s.q.SetDeviceAllowCodeConnect(ctx, db.SetDeviceAllowCodeConnectParams{
		ID:               did,
		UserID:           uid,
		AllowCodeConnect: allow,
	})
	if errors.Is(err, pgx.ErrNoRows) {
		return View{}, ErrNotFound
	}
	if err != nil {
		return View{}, fmt.Errorf("device: updating allow_code_connect: %w", err)
	}
	onlineMap, err := s.presence.OnlineSet(ctx, []string{row.ID.String()})
	if err != nil {
		return View{}, err
	}
	s.audit(ctx, uid, did, "device_code_connect_updated", ip)
	if s.onChange != nil {
		s.onChange(uid.String(), "")
	}
	return toView(row, onlineMap[row.ID.String()]), nil
}

func (s *Service) createWithConnectCode(ctx context.Context, uid pgtype.UUID, name, platform string, pubKey []byte) (db.Device, error) {
	for range connectCodeAttempts {
		code, err := GenerateConnectCode()
		if err != nil {
			return db.Device{}, err
		}
		row, err := s.q.CreateDevice(ctx, db.CreateDeviceParams{
			UserID:      uid,
			Name:        name,
			Platform:    platform,
			PublicKey:   pubKey,
			ConnectCode: &code,
		})
		if err == nil {
			return row, nil
		}
		if !isUniqueViolation(err) {
			return db.Device{}, fmt.Errorf("device: creating device: %w", err)
		}
	}
	return db.Device{}, errors.New("device: failed to allocate unique connect code")
}

func (s *Service) assignConnectCode(ctx context.Context, uid, did pgtype.UUID) (db.Device, error) {
	for range connectCodeAttempts {
		code, err := GenerateConnectCode()
		if err != nil {
			return db.Device{}, err
		}
		row, err := s.q.RotateDeviceConnectCode(ctx, db.RotateDeviceConnectCodeParams{
			ID:          did,
			UserID:      uid,
			ConnectCode: &code,
		})
		if err == nil {
			return row, nil
		}
		if errors.Is(err, pgx.ErrNoRows) {
			return db.Device{}, ErrNotFound
		}
		if !isUniqueViolation(err) {
			return db.Device{}, fmt.Errorf("device: rotating connect code: %w", err)
		}
	}
	return db.Device{}, errors.New("device: failed to allocate unique connect code")
}

// GenerateConnectCode returns a cryptographically random 9-digit numeric connect code in [100000000, 999999999].
func GenerateConnectCode() (string, error) {
	n, err := rand.Int(rand.Reader, big.NewInt(900000000))
	if err != nil {
		return "", fmt.Errorf("device: generating connect code: %w", err)
	}
	return fmt.Sprintf("%09d", 100000000+n.Int64()), nil
}

// NormalizeConnectCode strips spaces and hyphens and validates an exact 9-digit code starting with 1-9.
func NormalizeConnectCode(raw string) (string, error) {
	var b strings.Builder
	b.Grow(connectCodeDigits)
	for _, r := range raw {
		switch {
		case r == ' ' || r == '-' || r == '\t':
			continue
		case r >= '0' && r <= '9':
			b.WriteRune(r)
		default:
			return "", &InputError{Field: "connect_code", Message: "connect code must be 9 digits"}
		}
	}
	code := b.String()
	if len(code) != connectCodeDigits || code[0] == '0' {
		return "", &InputError{Field: "connect_code", Message: "connect code must be 9 digits starting with 1-9"}
	}
	return code, nil
}

func isUniqueViolation(err error) bool {
	var pgErr *pgconn.PgError
	return errors.As(err, &pgErr) && pgErr.Code == "23505"
}

// List returns every active device owned by userID with current online state.
func (s *Service) List(ctx context.Context, userID string) ([]View, error) {
	uid, err := parseUUID(userID)
	if err != nil {
		return nil, fmt.Errorf("device: invalid user id: %w", err)
	}
	rows, err := s.q.ListDevicesByUser(ctx, uid)
	if err != nil {
		return nil, fmt.Errorf("device: listing devices: %w", err)
	}
	ids := make([]string, len(rows))
	for i, r := range rows {
		ids[i] = r.ID.String()
	}
	onlineMap, err := s.presence.OnlineSet(ctx, ids)
	if err != nil {
		return nil, err
	}
	views := make([]View, len(rows))
	for i, r := range rows {
		views[i] = toView(r, onlineMap[ids[i]])
	}
	return views, nil
}

// Heartbeat updates last_seen_at and extends the device's online TTL.
func (s *Service) Heartbeat(ctx context.Context, userID, deviceID string) error {
	uid, did, err := parseUserAndDevice(userID, deviceID)
	if err != nil {
		return ErrNotFound
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer func() { _ = tx.Rollback(ctx) }()
	// Keep the device row locked until presence is written, so account
	// deletion's offline cleanup cannot be followed by this stale heartbeat.
	_, err = s.q.WithTx(tx).TouchDeviceSeen(ctx, db.TouchDeviceSeenParams{ID: did, UserID: uid})
	if errors.Is(err, pgx.ErrNoRows) {
		return ErrNotFound
	}
	if err != nil {
		return fmt.Errorf("device: heartbeat: %w", err)
	}
	if err = s.presence.MarkOnline(ctx, did.String(), PresenceTTL); err != nil {
		return err
	}
	return tx.Commit(ctx)
}

// Offline immediately marks the owned device offline.
func (s *Service) Offline(ctx context.Context, userID, deviceID string) error {
	uid, did, err := parseUserAndDevice(userID, deviceID)
	if err != nil {
		return ErrNotFound
	}
	dev, err := s.q.GetDeviceForUser(ctx, db.GetDeviceForUserParams{ID: did, UserID: uid})
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && dev.RevokedAt.Valid) {
		return ErrNotFound
	}
	if err != nil {
		return fmt.Errorf("device: loading device: %w", err)
	}
	return s.presence.MarkOffline(ctx, did.String())
}

// Revoke revokes the owned device, invalidates its refresh tokens, and marks it offline.
func (s *Service) Revoke(ctx context.Context, userID, deviceID string, ip netip.Addr) error {
	uid, did, err := parseUserAndDevice(userID, deviceID)
	if err != nil {
		return ErrNotFound
	}
	rows, err := s.q.RevokeDevice(ctx, db.RevokeDeviceParams{ID: did, UserID: uid})
	if err != nil {
		return fmt.Errorf("device: revoking device: %w", err)
	}
	if rows == 0 {
		return ErrNotFound
	}
	if _, err := s.q.RevokeRefreshTokensByDevice(ctx, db.RevokeRefreshTokensByDeviceParams{DeviceID: did, UserID: uid}); err != nil {
		return fmt.Errorf("device: revoking device refresh tokens: %w", err)
	}
	if err := s.presence.MarkOffline(ctx, did.String()); err != nil {
		return err
	}
	s.audit(ctx, uid, did, "device_revoked", ip)
	if s.onChange != nil {
		s.onChange(uid.String(), did.String())
	}
	return nil
}

func (s *Service) audit(ctx context.Context, userID, deviceID pgtype.UUID, event string, ip netip.Addr) {
	params := db.CreateAuditEventParams{UserID: userID, DeviceID: deviceID, Type: event, Meta: json.RawMessage("{}")}
	if ip.IsValid() {
		params.Ip = &ip
	}
	if err := s.q.CreateAuditEvent(ctx, params); err != nil {
		s.log.ErrorContext(ctx, "writing device audit event failed", "type", event, "err", err)
	}
}

func validateName(in string) (string, error) {
	name := strings.TrimSpace(in)
	if name == "" || utf8.RuneCountInString(name) > maxNameRunes {
		return "", &InputError{Field: "name", Message: "device name must be between 1 and 64 characters"}
	}
	return name, nil
}

func validatePlatform(in string) (string, error) {
	p := strings.ToLower(strings.TrimSpace(in))
	switch p {
	case "macos", "windows", "linux", "android", "ios":
		return p, nil
	default:
		return "", &InputError{Field: "platform", Message: "unsupported device platform"}
	}
}

func decodePublicKey(in string) ([]byte, error) {
	raw := strings.TrimSpace(in)
	if raw == "" {
		return nil, &InputError{Field: "public_key", Message: "a 32-byte Ed25519 public key is required"}
	}
	var key []byte
	var err error
	for _, enc := range []*base64.Encoding{base64.StdEncoding, base64.RawStdEncoding, base64.URLEncoding, base64.RawURLEncoding} {
		key, err = enc.DecodeString(raw)
		if err == nil && len(key) == publicKeyBytes {
			return key, nil
		}
	}
	return nil, &InputError{Field: "public_key", Message: "public_key must decode to 32 bytes"}
}

func parseUUID(s string) (pgtype.UUID, error) {
	var id pgtype.UUID
	if err := id.Scan(strings.TrimSpace(s)); err != nil || !id.Valid {
		return pgtype.UUID{}, errors.New("invalid uuid")
	}
	return id, nil
}

func parseUserAndDevice(userID, deviceID string) (pgtype.UUID, pgtype.UUID, error) {
	uid, err := parseUUID(userID)
	if err != nil {
		return pgtype.UUID{}, pgtype.UUID{}, err
	}
	did, err := parseUUID(deviceID)
	if err != nil {
		return pgtype.UUID{}, pgtype.UUID{}, err
	}
	return uid, did, nil
}

func toRecord(dev db.Device) Record {
	code := ""
	if dev.ConnectCode != nil {
		code = strings.TrimSpace(*dev.ConnectCode)
	}
	return Record{
		ID:               dev.ID.String(),
		UserID:           dev.UserID.String(),
		Name:             dev.Name,
		Platform:         dev.Platform,
		PublicKey:        append([]byte(nil), dev.PublicKey...),
		ConnectCode:      code,
		AllowCodeConnect: dev.AllowCodeConnect,
	}
}

func toView(d db.Device, online bool) View {
	var seen *time.Time
	if d.LastSeenAt.Valid {
		t := d.LastSeenAt.Time.UTC()
		seen = &t
	}
	code := ""
	if d.ConnectCode != nil {
		code = strings.TrimSpace(*d.ConnectCode)
	}
	return View{
		ID:               d.ID.String(),
		Name:             d.Name,
		Platform:         d.Platform,
		Online:           online,
		LastSeenAt:       seen,
		ConnectCode:      code,
		AllowCodeConnect: d.AllowCodeConnect,
	}
}
