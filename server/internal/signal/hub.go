// Package signal implements the Protobuf-over-WebSocket signaling hub and presence broadcaster.
package signal

import (
	"context"
	"crypto/ed25519"
	"crypto/sha256"
	"errors"
	"log/slog"
	"net/http"
	"sync"
	"time"

	"github.com/coder/websocket"
	"github.com/redis/go-redis/v9"
	"google.golang.org/protobuf/proto"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/device"
	signalv1 "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
)

// Authenticator validates JWT access tokens.
type Authenticator interface {
	Authenticate(ctx context.Context, accessToken string) (account.User, error)
}

// DeviceService exposes device lookup and online/offline state updates needed by signaling.
type DeviceService interface {
	LookupActiveForUser(ctx context.Context, userID, deviceID string) (device.Record, error)
	LookupActiveByConnectCode(ctx context.Context, code string) (device.Record, error)
	LookupActiveByID(ctx context.Context, deviceID string) (device.Record, error)
	Heartbeat(ctx context.Context, userID, deviceID string) error
	Offline(ctx context.Context, userID, deviceID string) error
}

// TURNIssuer issues session-scoped STUN/TURN credentials.
type TURNIssuer interface {
	Issue(ctx context.Context, sessionID string, ttl time.Duration, directOnly bool) (*signalv1.IceServer, error)
}

// Managed relays cannot consult the local session guard on each allocation.
type turnRevoker interface {
	Revoke(ctx context.Context, username string) error
}

// Config configures a signaling Hub.
type Config struct {
	ContinuityCache *redis.Client
	Accounts        Authenticator
	Devices         DeviceService
	TURN            TURNIssuer
	RelayBudget     RelayBudget
	DirectOnly      bool
	Sessions        SessionStore
	Limiter         ratelimit.Limiter
	TamperSDP       bool
	AcceptTimeout   time.Duration
	Logger          *slog.Logger
}

const codeConnectLimitPerMinute = 10

type clientConn struct {
	verified      bool
	network       string
	signingKey    []byte
	continuity    bool
	keyHash       [32]byte
	cloudflareTLS bool
	relayBudget   bool
	relayRequired bool
	parallelFiles bool // Independent signed file leases per distinct peer.
	ws            *websocket.Conn
	userID        string
	deviceID      string
	deviceName    string
	platform      string
	out           chan []byte
	outMu         sync.RWMutex
	closed        bool
}

func (c *clientConn) send(msg *signalv1.ServerMessage) bool {
	payload, err := proto.Marshal(msg)
	if err != nil {
		return false
	}
	c.outMu.RLock()
	defer c.outMu.RUnlock()
	if c.closed {
		return false
	}
	select {
	case c.out <- payload:
		return true
	default:
		return false
	}
}

func (c *clientConn) kick(reason signalv1.KickReason) {
	c.closeWith(&signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_Kicked{
			Kicked: &signalv1.Kicked{Reason: reason},
		},
	})
}

func (c *clientConn) shutdown() {
	c.closeWith(nil)
}

func (c *clientConn) closeWith(last *signalv1.ServerMessage) {
	c.outMu.Lock()
	defer c.outMu.Unlock()
	if c.closed {
		return
	}
	if last != nil {
		if payload, err := proto.Marshal(last); err == nil {
			select {
			case c.out <- payload:
			default:
			}
		}
	}
	c.closed = true
	close(c.out)
}

type liveSession struct {
	relayReady         bool
	preferRelay        bool
	relayBusy          bool
	relaySeq           uint64
	grant              *relayGrant
	turnUsername       string
	signedOffer        bool
	releasePending     bool
	crossAccount       bool
	lease              *continuityLease
	id                 string
	userID             string
	controllerUserID   string
	hostUserID         string
	controller         string
	controllerName     string
	controllerPlatform string
	host               string
	hostName           string
	hostPlatform       string
	accepted           bool
	accountAuthCapable bool
	transferRoute      uint32
	timer              *time.Timer
}

// Hub maintains authenticated WebSocket connections, real-time presence, and session relays.
type Hub struct {
	cache         *redis.Client
	accounts      Authenticator
	devices       DeviceService
	turn          TURNIssuer
	budget        RelayBudget
	directOnly    bool
	sessions      SessionStore
	limiter       ratelimit.Limiter
	tamperSDP     bool
	acceptTimeout time.Duration
	log           *slog.Logger

	mu       sync.RWMutex
	byDevice map[string]*clientConn
	byUser   map[string]map[string]*clientConn
	liveByID map[string]*liveSession
}

// NewHub creates a signaling Hub.
func NewHub(cfg Config) *Hub {
	logger := cfg.Logger
	if logger == nil {
		logger = slog.Default()
	}
	timeout := cfg.AcceptTimeout
	if timeout <= 0 {
		timeout = connectAcceptTimeout
	}
	return &Hub{
		cache:         cfg.ContinuityCache,
		accounts:      cfg.Accounts,
		devices:       cfg.Devices,
		turn:          cfg.TURN,
		budget:        cfg.RelayBudget,
		directOnly:    cfg.DirectOnly,
		sessions:      cfg.Sessions,
		limiter:       cfg.Limiter,
		tamperSDP:     cfg.TamperSDP,
		acceptTimeout: timeout,
		log:           logger,
		byDevice:      map[string]*clientConn{},
		byUser:        map[string]map[string]*clientConn{},
		liveByID:      map[string]*liveSession{},
	}
}

// ServeHTTP upgrades an HTTP request to a binary Protobuf WebSocket signaling session.
func (h *Hub) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	ws, err := websocket.Accept(w, r, &websocket.AcceptOptions{InsecureSkipVerify: true})
	if err != nil {
		h.log.Debug("websocket accept failed", "err", err)
		return
	}
	ws.SetReadLimit(maxFrameBytes)
	defer func() { _ = ws.CloseNow() }()

	ctx := r.Context()
	conn, ok := h.authenticateConn(ctx, ws, r.RemoteAddr, r.Header)
	if !ok {
		return
	}
	defer h.unregisterConn(conn)

	writeDone := make(chan struct{})
	go func() {
		defer close(writeDone)
		h.writeLoop(ctx, conn)
	}()

	h.readLoop(ctx, conn)
	conn.shutdown()
	<-writeDone
}

// IsSessionActive reports whether sessionID is currently open in the hub (used by TURN auth).
func (h *Hub) IsSessionActive(sessionID string) bool {
	h.mu.RLock()
	defer h.mu.RUnlock()
	_, ok := h.liveByID[sessionID]
	return ok
}

// IsSessionAccepted admits TURN only after the current host accepted the offer.
// Map membership alone also includes pending offers, including reused UUIDs.
func (h *Hub) IsSessionAccepted(sessionID string) bool {
	h.mu.RLock()
	defer h.mu.RUnlock()
	session, ok := h.liveByID[sessionID]
	return ok && session.accepted && (session.releasePending || session.lease == nil || session.resumable(time.Now()))
}

// NotifyDeviceChanged broadcasts DeviceListChanged and kicks revokedDeviceID if provided.
func (h *Hub) NotifyDeviceChanged(userID, revokedDeviceID string) {
	var kicked *clientConn
	var peers []*clientConn
	h.mu.Lock()
	if revokedDeviceID != "" {
		if existing, ok := h.byDevice[revokedDeviceID]; ok && existing.userID == userID {
			delete(h.byDevice, revokedDeviceID)
			if uMap := h.byUser[userID]; uMap != nil {
				delete(uMap, revokedDeviceID)
				if len(uMap) == 0 {
					delete(h.byUser, userID)
				}
			}
			kicked = existing
		}
	}
	for _, peer := range h.byUser[userID] {
		peers = append(peers, peer)
	}
	h.mu.Unlock()

	if revokedDeviceID != "" {
		h.endDeviceSessions(context.Background(), revokedDeviceID, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
	}
	if kicked != nil {
		kicked.kick(signalv1.KickReason_KICK_REASON_DEVICE_REVOKED)
	}
	msg := &signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_DeviceListChanged{
			DeviceListChanged: &signalv1.DeviceListChanged{},
		},
	}
	for _, peer := range peers {
		peer.send(msg)
	}
}

func (h *Hub) authenticateConn(ctx context.Context, ws *websocket.Conn, remoteAddr string, headers http.Header) (*clientConn, bool) {
	nonce, err := randomNonce()
	if err != nil {
		return nil, false
	}
	if err := writeProto(ctx, ws, &signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_Challenge{Challenge: &signalv1.Challenge{Nonce: nonce}},
	}); err != nil {
		return nil, false
	}

	helloCtx, cancel := context.WithTimeout(ctx, helloTimeout)
	defer cancel()
	msg, err := readProto(helloCtx, ws)
	if err != nil {
		return nil, false
	}
	hello := msg.GetHello()
	if hello == nil {
		h.sendErrorClose(ctx, ws, signalv1.ErrorCode_ERROR_CODE_UNAUTHENTICATED, "expected hello")
		return nil, false
	}
	user, err := h.accounts.Authenticate(helloCtx, hello.GetAccessToken())
	if err != nil {
		h.sendErrorClose(ctx, ws, signalv1.ErrorCode_ERROR_CODE_UNAUTHENTICATED, "invalid access token")
		return nil, false
	}
	rec, err := h.devices.LookupActiveForUser(helloCtx, user.ID, hello.GetDeviceId())
	if err != nil || len(rec.PublicKey) != ed25519.PublicKeySize {
		h.sendErrorClose(ctx, ws, signalv1.ErrorCode_ERROR_CODE_UNAUTHENTICATED, "unknown or revoked device")
		return nil, false
	}
	if !ed25519.Verify(ed25519.PublicKey(rec.PublicKey), nonce, hello.GetNonceSignature()) {
		h.log.Warn("signal hello signature rejected", "device_id", rec.ID, "ip", remoteAddrHost(remoteAddr).String())
		h.sendErrorClose(ctx, ws, signalv1.ErrorCode_ERROR_CODE_UNAUTHENTICATED, "invalid device signature")
		return nil, false
	}

	conn := &clientConn{
		verified: user.EmailVerified, network: relayNetwork(remoteAddr),
		signingKey:    append([]byte(nil), rec.PublicKey...),
		continuity:    hello.GetSupportsContinuity(),
		relayBudget:   hello.GetSupportsRelayBudget(),
		relayRequired: hello.GetRelayRequired(),
		keyHash:       sha256.Sum256(rec.PublicKey),
		parallelFiles: headers.Get("X-AnkiDesk-Transfer-Slots") == "5",
		cloudflareTLS: headers.Get("X-AnkiDesk-Cloudflare-TLS") == "1",
		ws:            ws,
		userID:        user.ID,
		deviceID:      rec.ID,
		deviceName:    rec.Name,
		platform:      rec.Platform,
		out:           make(chan []byte, outboundQueueSize),
	}
	if err := h.devices.Heartbeat(ctx, user.ID, rec.ID); err != nil {
		return nil, false
	}
	valid := h.validateClaims(helloCtx, conn, hello.Claims)
	replaced := h.installConnection(conn, valid)
	if replaced != nil {
		replaced.kick(signalv1.KickReason_KICK_REASON_REPLACED)
	}
	// Deletion/revocation may have notified the hub while this hello was
	// between its database checks and installation. Recheck after publishing;
	// any later deletion will now find and kick this connection.
	if _, err := h.devices.LookupActiveForUser(helloCtx, user.ID, rec.ID); err != nil {
		h.NotifyDeviceChanged(user.ID, rec.ID)
		return nil, false
	}
	h.broadcastPresence(conn.userID, conn.deviceID, true)
	return conn, true
}

func (h *Hub) unregisterConn(conn *clientConn) {
	h.mu.Lock()
	cur, ok := h.byDevice[conn.deviceID]
	isCurrent := ok && cur == conn
	var terminate []*liveSession
	if isCurrent {
		now := time.Now()
		for _, s := range h.liveByID {
			if !s.includes(conn.deviceID) {
				continue
			}
			if s.resumable(now) {
				if _, existing := s.lease.missing[conn.deviceID]; !existing {
					s.lease.missing[conn.deviceID] = now.Add(signalGrace)
				}
				h.scheduleLeaseLocked(s)
			} else {
				terminate = append(terminate, s)
			}
		}
		delete(h.byDevice, conn.deviceID)
		if uMap := h.byUser[conn.userID]; uMap != nil {
			delete(uMap, conn.deviceID)
			if len(uMap) == 0 {
				delete(h.byUser, conn.userID)
			}
		}
	}
	h.mu.Unlock()

	if !isCurrent {
		return
	}
	cleanupCtx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	// Transport loss is retryable; an explicit SessionEnd still uses PEER_CLOSED.
	for _, s := range terminate {
		h.endIfCurrent(s, signalv1.EndReason_END_REASON_TARGET_OFFLINE, conn.deviceID)
	}
	h.mu.RLock()
	missing := h.byDevice[conn.deviceID] == nil
	h.mu.RUnlock()
	if !missing {
		return
	}
	if err := h.devices.Offline(cleanupCtx, conn.userID, conn.deviceID); err != nil && !errors.Is(err, device.ErrNotFound) {
		h.log.Warn("mark offline on disconnect failed", "device_id", conn.deviceID, "err", err)
	}
	h.broadcastPresence(conn.userID, conn.deviceID, false)
}

func (h *Hub) broadcastPresence(userID, deviceID string, online bool) {
	h.mu.RLock()
	peers := make([]*clientConn, 0, len(h.byUser[userID]))
	for id, c := range h.byUser[userID] {
		if id != deviceID {
			peers = append(peers, c)
		}
	}
	h.mu.RUnlock()

	msg := &signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_PresenceUpdate{
			PresenceUpdate: &signalv1.PresenceUpdate{DeviceId: deviceID, Online: online},
		},
	}
	for _, peer := range peers {
		peer.send(msg)
	}
}

func (h *Hub) writeLoop(ctx context.Context, conn *clientConn) {
	for payload := range conn.out {
		wCtx, cancel := context.WithTimeout(ctx, 5*time.Second)
		err := conn.ws.Write(wCtx, websocket.MessageBinary, payload)
		cancel()
		if err != nil {
			_ = conn.ws.CloseNow()
			return
		}
	}
	_ = conn.ws.Close(websocket.StatusNormalClosure, "")
}

func (h *Hub) readLoop(ctx context.Context, conn *clientConn) {
	for {
		msg, err := readProto(ctx, conn.ws)
		if err != nil {
			return
		}
		h.dispatchMessage(ctx, conn, msg)
	}
}

func (h *Hub) dispatchMessage(ctx context.Context, conn *clientConn, msg *signalv1.ClientMessage) {
	switch p := msg.GetPayload().(type) {
	case *signalv1.ClientMessage_Ping:
		if err := h.devices.Heartbeat(ctx, conn.userID, conn.deviceID); err != nil {
			conn.kick(signalv1.KickReason_KICK_REASON_DEVICE_REVOKED)
			return
		}
		h.touchLeases(ctx, conn)
		conn.send(&signalv1.ServerMessage{
			Payload: &signalv1.ServerMessage_Pong{Pong: &signalv1.Pong{Nonce: p.Ping.GetNonce()}},
		})
	case *signalv1.ClientMessage_RelayRequest:
		h.handleRelay(ctx, conn, p.RelayRequest)
	case *signalv1.ClientMessage_TransferRequest:
		req := p.TransferRequest
		if req.GetRoute() < 1 || req.GetRoute() > 3 || (h.guarded() && req.GetRoute() != 1) {
			h.sendSessionEnded(conn, req.GetSessionId(), signalv1.EndReason_END_REASON_REJECTED)
			return
		}
		h.requestSession(ctx, conn, &signalv1.ConnectRequest{
			SessionId:           req.GetSessionId(),
			TargetDeviceId:      req.GetTargetDeviceId(),
			TargetConnectCode:   req.GetTargetConnectCode(),
			SupportsAccountAuth: true,
		}, req.GetRoute())
	case *signalv1.ClientMessage_ConnectRequest:
		h.handleConnectRequest(ctx, conn, p.ConnectRequest)
	case *signalv1.ClientMessage_ConnectResponse:
		h.handleConnectResponse(ctx, conn, p.ConnectResponse)
	case *signalv1.ClientMessage_Sdp:
		h.handleForwardSDP(conn, p.Sdp)
	case *signalv1.ClientMessage_Ice:
		h.handleForwardICE(conn, p.Ice)
	case *signalv1.ClientMessage_SessionEnd:
		h.mu.Lock()
		s := h.liveByID[p.SessionEnd.GetSessionId()]
		if h.byDevice[conn.deviceID] != conn || s == nil || !s.includes(conn.deviceID) {
			h.mu.Unlock()
			return
		}
		h.endLocked(ctx, s, signalv1.EndReason_END_REASON_PEER_CLOSED, conn.deviceID)
	case *signalv1.ClientMessage_TakeoverDecision, *signalv1.ClientMessage_DesktopRelease:
		// Legacy takeover and role-switch control frames are retired; ignore cleanly.
		return
	case *signalv1.ClientMessage_AuthFailureReport:
		h.handleAuthFailureReport(ctx, conn, p.AuthFailureReport)
	default:
		conn.send(&signalv1.ServerMessage{
			Payload: &signalv1.ServerMessage_Error{
				Error: &signalv1.ServerError{
					Code:    signalv1.ErrorCode_ERROR_CODE_INVALID_MESSAGE,
					Message: "unsupported payload",
				},
			},
		})
	}
}

func (h *Hub) handleConnectRequest(ctx context.Context, conn *clientConn, req *signalv1.ConnectRequest) {
	h.requestSession(ctx, conn, req, 0)
}

// canReserveLocked is called under h.mu, after account and ownership checks.
// A file capability changes the concurrency limit only; it cannot grant a
// session, skip confirmation or widen the authority of a desktop connection.
func (h *Hub) canReserveLocked(from, to *clientConn, route uint32) bool {
	left, right := 0, 0
	for _, live := range h.liveByID {
		if (route == 0) != (live.transferRoute == 0) {
			continue
		}
		if route == 0 {
			if live.host == to.deviceID || live.host == from.deviceID || live.controller == to.deviceID {
				return false
			}
			continue
		}
		a := live.host == from.deviceID || live.controller == from.deviceID
		b := live.host == to.deviceID || live.controller == to.deviceID
		if a && b {
			return false
		} // Both directions compete for the same pair.
		if a {
			left++
		}
		if b {
			right++
		}
	}
	return (left == 0 || (from.parallelFiles && left < 5)) && (right == 0 || (to.parallelFiles && right < 5))
}

func (h *Hub) hasActiveDesktopPairLocked(a, b string) bool {
	for _, live := range h.liveByID {
		if live.transferRoute == 0 && live.accepted && live.includes(a) && live.includes(b) {
			return true
		}
	}
	return false
}

func (h *Hub) requestSession(ctx context.Context, conn *clientConn, req *signalv1.ConnectRequest, route uint32) {
	sid := req.GetSessionId()
	targetID := req.GetTargetDeviceId()
	targetCode := req.GetTargetConnectCode()
	if _, err := scanUUID(sid); err != nil || (targetCode == "" && (targetID == "" || targetID == conn.deviceID)) {
		h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
		return
	}
	if req.GetRequestTakeover() {
		h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_HOST_BUSY)
		return
	}
	if h.limiter != nil {
		dec, err := h.limiter.Allow(ctx, "sig_conn:"+conn.userID, connectLimitPerMinute, time.Minute)
		if err != nil || !dec.Allowed {
			conn.send(&signalv1.ServerMessage{
				Payload: &signalv1.ServerMessage_Error{
					Error: &signalv1.ServerError{Code: signalv1.ErrorCode_ERROR_CODE_RATE_LIMITED, Message: "rate limited"},
				},
			})
			return
		}
		if targetCode != "" {
			codeDec, err := h.limiter.Allow(ctx, "sig_code:"+conn.userID, codeConnectLimitPerMinute, time.Minute)
			if err != nil || !codeDec.Allowed {
				conn.send(&signalv1.ServerMessage{
					Payload: &signalv1.ServerMessage_Error{
						Error: &signalv1.ServerError{Code: signalv1.ErrorCode_ERROR_CODE_RATE_LIMITED, Message: "rate limited"},
					},
				})
				return
			}
		}
	}

	var targetRec device.Record
	var err error
	crossAccount := false
	if targetCode != "" {
		targetRec, err = h.devices.LookupActiveByConnectCode(ctx, targetCode)
		if err != nil || targetRec.ID == conn.deviceID {
			h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
			return
		}
		crossAccount = targetRec.UserID != conn.userID
		if crossAccount && !targetRec.AllowCodeConnect {
			h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_CODE_DISABLED)
			return
		}
		targetID = targetRec.ID
	} else {
		targetRec, err = h.devices.LookupActiveForUser(ctx, conn.userID, targetID)
		if err != nil {
			if route == 0 {
				h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
				return
			}
			h.mu.RLock()
			paired := h.hasActiveDesktopPairLocked(conn.deviceID, targetID)
			h.mu.RUnlock()
			if !paired {
				h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
				return
			}
			targetRec, err = h.devices.LookupActiveByID(ctx, targetID)
			if err != nil || targetRec.ID == conn.deviceID {
				h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
				return
			}
			crossAccount = targetRec.UserID != conn.userID
		}
	}

	ctrlName, ctrlPlatform := conn.deviceName, conn.platform
	if ctrlName == "" || ctrlPlatform == "" {
		if ctrlRec, cErr := h.devices.LookupActiveForUser(ctx, conn.userID, conn.deviceID); cErr == nil {
			if ctrlName == "" {
				ctrlName = ctrlRec.Name
			}
			if ctrlPlatform == "" {
				ctrlPlatform = ctrlRec.Platform
			}
		}
	}

	h.mu.Lock()
	if h.byDevice[conn.deviceID] != conn {
		h.mu.Unlock()
		return
	}
	targetConn := h.byDevice[targetID]
	if targetConn == nil || targetConn.userID != targetRec.UserID {
		h.mu.Unlock()
		h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_TARGET_OFFLINE)
		return
	}
	if _, exists := h.liveByID[sid]; exists {
		h.mu.Unlock()
		h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
		return
	}
	// Reserve roles as soon as a session is pending; strict single-role and no multi-control.
	signed := route == 0 && req.GetSignedDesktopOffer() && len(conn.signingKey) == ed25519.PublicKeySize
	if !h.canReserveLocked(conn, targetConn, route) {
		h.mu.Unlock()
		h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_HOST_BUSY)
		return
	}
	preferRelay := h.guarded() && (req.GetPreferRelay() || conn.relayRequired || targetConn.relayRequired)
	if preferRelay && (route != 0 || !conn.relayBudget || !targetConn.relayBudget || h.directOnly || h.budget == nil) {
		h.mu.Unlock()
		h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_RELAY_DENIED)
		return
	}
	sess := &liveSession{
		preferRelay:        preferRelay,
		id:                 sid,
		userID:             conn.userID,
		controllerUserID:   conn.userID,
		hostUserID:         targetRec.UserID,
		crossAccount:       crossAccount,
		controller:         conn.deviceID,
		controllerName:     ctrlName,
		controllerPlatform: ctrlPlatform,
		host:               targetID,
		hostName:           targetRec.Name,
		hostPlatform:       targetRec.Platform,
		accountAuthCapable: req.GetSupportsAccountAuth(),
		signedOffer:        signed,
		transferRoute:      route,
	}
	h.reserveLocked(sess)
	h.mu.Unlock()
	h.inviteSession(ctx, conn, targetConn, sess)
}

func (h *Hub) reserveLocked(sess *liveSession) {
	sid := sess.id
	sess.timer = time.AfterFunc(h.acceptTimeout, func() {
		h.mu.Lock()
		if h.liveByID[sid] != sess || sess.accepted {
			h.mu.Unlock()
			return
		}
		h.endLocked(context.Background(), sess, signalv1.EndReason_END_REASON_TIMEOUT, "")
	})
	h.liveByID[sid] = sess
}

func (h *Hub) inviteSession(ctx context.Context, conn, targetConn *clientConn, sess *liveSession) {
	sid, route, targetID := sess.id, sess.transferRoute, sess.host
	if h.sessions != nil {
		if err := h.sessions.CreateSession(ctx, sid, conn.userID, conn.deviceID, targetID); err != nil {
			h.log.Error("create connect_session failed", "session_id", sid, "err", err)
			h.mu.Lock()
			if h.liveByID[sid] == sess {
				delete(h.liveByID, sid)
				sess.timer.Stop()
			}
			h.mu.Unlock()
			h.sendSessionEnded(conn, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED)
			return
		}
		_ = h.sessions.Audit(ctx, conn.userID, conn.deviceID, "session_requested", map[string]any{
			"session_id":     sid,
			"host_device_id": targetID,
			"transfer_route": route,
		})
	}
	h.mu.RLock()
	current := h.liveByID[sid] == sess && h.byDevice[conn.deviceID] == conn && h.byDevice[targetID] == targetConn
	crossAccount := sess.crossAccount
	ctrlName := sess.controllerName
	ctrlPlatform := sess.controllerPlatform
	h.mu.RUnlock()
	if !current {
		h.endIfCurrent(sess, signalv1.EndReason_END_REASON_TARGET_OFFLINE, "")
		return
	}
	if route != 0 {
		targetConn.send(&signalv1.ServerMessage{Payload: &signalv1.ServerMessage_TransferInvite{
			TransferInvite: &signalv1.TransferInvite{
				SessionId:        sid,
				SenderDeviceId:   conn.deviceID,
				Route:            route,
				CrossAccount:     crossAccount,
				SenderDeviceName: ctrlName,
			},
		}})
		return
	}
	var signingKey []byte
	if sess.signedOffer {
		signingKey = conn.signingKey
	}
	targetConn.send(&signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_IncomingConnect{
			IncomingConnect: &signalv1.IncomingConnect{
				SessionId:            sid,
				ControllerDeviceId:   conn.deviceID,
				ControllerSigningKey: signingKey,
				PasswordRequested:    sess.signedOffer && !sess.accountAuthCapable,
				CrossAccount:         crossAccount,
				ControllerDeviceName: ctrlName,
				ControllerPlatform:   ctrlPlatform,
			},
		},
	})
}

func (h *Hub) handleConnectResponse(ctx context.Context, conn *clientConn, resp *signalv1.ConnectResponse) {
	sid := resp.GetSessionId()
	h.mu.Lock()
	sess := h.liveByID[sid]
	if sess == nil || sess.host != conn.deviceID || sess.hostUserID != conn.userID || h.byDevice[conn.deviceID] != conn || sess.accepted {
		h.mu.Unlock()
		return
	}
	if n := len(resp.GetDesktopChallenge()); n != 0 && (n != 32 || !sess.signedOffer) {
		h.endLocked(ctx, sess, signalv1.EndReason_END_REASON_NOT_AUTHORIZED, conn.deviceID)
		return
	}
	if !resp.GetAccepted() || (sess.transferRoute != 0 && !resp.GetAllowAccountAuth()) || (h.guarded() && sess.transferRoute > 1) {
		reason := signalv1.EndReason_END_REASON_REJECTED
		if !resp.GetAccepted() && resp.GetRejectReason() == signalv1.RejectReason_REJECT_REASON_BUSY {
			reason = signalv1.EndReason_END_REASON_HOST_BUSY
		}
		h.mu.Unlock()
		h.endSession(ctx, sid, reason, conn.deviceID)
		return
	}
	if sess.timer != nil {
		sess.timer.Stop()
	}
	sess.accepted = true
	ctrlConn := h.byDevice[sess.controller]
	hostConn := h.byDevice[sess.host]
	h.mu.Unlock()

	if ctrlConn == nil || hostConn == nil || ctrlConn.userID != sess.controllerUserID || hostConn.userID != sess.hostUserID {
		h.endSession(ctx, sid, signalv1.EndReason_END_REASON_TARGET_OFFLINE, "")
		return
	}
	var accountSecret []byte
	if sess.accountAuthCapable && resp.GetAllowAccountAuth() {
		var err error
		accountSecret, err = randomNonce()
		if err != nil {
			h.endSession(ctx, sid, signalv1.EndReason_END_REASON_NOT_AUTHORIZED, "")
			return
		}
	}
	var iceServers []*signalv1.IceServer
	var turnUsername string
	var initial *relayGrant
	if sess.preferRelay {
		// A failed P2P attempt or an explicit proxy starts a new, independently
		// accepted session. Neither peer receives credentials before authorization.
		if h.directOnly || h.budget == nil || h.turn == nil || !ctrlConn.relayBudget || !hostConn.relayBudget || sess.transferRoute != 0 {
			h.endIfCurrent(sess, signalv1.EndReason_END_REASON_RELAY_DENIED, "")
			return
		}
		op, cancel := context.WithTimeout(ctx, 9*time.Second)
		grant, ice, err := h.authorizeRelay(op, sess, nil)
		cancel()
		if err != nil {
			h.endIfCurrent(sess, signalv1.EndReason_END_REASON_RELAY_DENIED, "")
			return
		}
		initial = grant
		iceServers = []*signalv1.IceServer{ice}
	} else if h.turn != nil {
		// External issuance can take seconds. Keep it outside the hub lock and
		// recheck ownership before depositing a reconnect lease or sending keys.
		ice, err := h.turn.Issue(ctx, sid, relayCredentialTTL, h.guarded() || sess.transferRoute == 1)
		if err != nil {
			h.log.Warn("TURN credential unavailable", "error", err)
			if sess.transferRoute >= 2 {
				h.endIfCurrent(sess, signalv1.EndReason_END_REASON_TIMEOUT, "")
				return
			}
		}
		if ice != nil {
			if h.guarded() {
				ice = stunOnly(ice)
			}
			iceServers = append(iceServers, ice)
			if _, managed := h.turn.(turnRevoker); managed {
				turnUsername = ice.Username
			}
		}
		h.mu.Lock()
		if h.liveByID[sid] != sess || h.byDevice[sess.controller] != ctrlConn || h.byDevice[sess.host] != hostConn {
			h.mu.Unlock()
			h.revokeTURN(turnUsername)
			h.endIfCurrent(sess, signalv1.EndReason_END_REASON_TARGET_OFFLINE, "")
			return
		}
		sess.turnUsername = turnUsername
		h.mu.Unlock()
	}
	var cp, hp []byte
	var lease *continuityLease
	if initial == nil && ctrlConn.continuity && hostConn.continuity && (len(accountSecret) == 32 || (sess.signedOffer && len(resp.GetDesktopChallenge()) == 32)) {
		cp, _ = randomNonce()
		hp, _ = randomNonce()
		if len(cp) == 32 && len(hp) == 32 {
			r := leaseRecord{
				TURNUsername:   turnUsername,
				SignedOffer:    sess.signedOffer,
				ID:             sid,
				User:           sess.controllerUserID,
				ControllerUser: sess.controllerUserID,
				HostUser:       sess.hostUserID,
				Controller:     sess.controller,
				Host:           sess.host,
				Route:          sess.transferRoute,
				ControllerHash: sha256.Sum256(cp),
				HostHash:       sha256.Sum256(hp),
				ControllerKey:  ctrlConn.keyHash,
				HostKey:        hostConn.keyHash,
				Expires:        time.Now().Add(relayCredentialTTL),
			}
			if h.persistLease(ctx, r) {
				lease = &continuityLease{record: r, missing: map[string]time.Time{}}
			}
		}
		if lease == nil {
			cp, hp = nil, nil
		}
	}
	h.mu.Lock()
	if h.liveByID[sid] != sess || h.byDevice[sess.controller] != ctrlConn || h.byDevice[sess.host] != hostConn {
		h.mu.Unlock()
		if initial != nil {
			h.releaseGrant(initial)
		}
		if lease != nil {
			h.discardLease(ctx, lease.record)
		}
		h.endIfCurrent(sess, signalv1.EndReason_END_REASON_TARGET_OFFLINE, "")
		return
	}
	var grantUpdate *signalv1.RelayUpdate
	if initial != nil {
		sess.grant = initial
		sess.relaySeq = 1
		grantUpdate = initial.update(sid, 1)
		if grantUpdate == nil {
			h.endLocked(ctx, sess, signalv1.EndReason_END_REASON_RELAY_DENIED, "")
			return
		}
	}
	sess.lease = lease
	if lease != nil {
		h.scheduleLeaseLocked(sess)
	}
	sess.relayReady = h.budget != nil && !h.directOnly && sess.transferRoute == 0 && ctrlConn.relayBudget && hostConn.relayBudget
	readyFor := func(recipient *clientConn, proof []byte, peerID, peerName, peerPlatform string) *signalv1.ServerMessage {
		var update *signalv1.RelayUpdate
		if grantUpdate != nil {
			update = proto.Clone(grantUpdate).(*signalv1.RelayUpdate)
			update.IceServers = recipient.compatibleICE(iceServers)
		}
		return &signalv1.ServerMessage{Payload: &signalv1.ServerMessage_SessionReady{SessionReady: &signalv1.SessionReady{
			SessionId:            sid,
			IceServers:           recipient.compatibleICE(iceServers),
			CanRequestRelay:      initial == nil && sess.relayReady && recipient == ctrlConn,
			RelayGrant:           update,
			AccountSessionSecret: accountSecret,
			TransferRoute:        sess.transferRoute,
			ContinuityProof:      proof,
			DesktopChallenge:     resp.GetDesktopChallenge(),
			PeerDeviceId:         peerID,
			PeerDeviceName:       peerName,
			PeerPlatform:         peerPlatform,
		}}}
	}
	delivered := ctrlConn.send(readyFor(ctrlConn, cp, sess.host, sess.hostName, sess.hostPlatform)) &&
		hostConn.send(readyFor(hostConn, hp, sess.controller, sess.controllerName, sess.controllerPlatform))
	h.mu.Unlock()
	if !delivered {
		h.endIfCurrent(sess, signalv1.EndReason_END_REASON_TARGET_OFFLINE, "")
	}
}

// Legacy Windows workers reject the entire desktop grant if given an
// unrecognized TLS origin. Retain P2P and UDP for them, without downgrading
// the other peer or changing the self-hosted rollback configuration.
func (c *clientConn) compatibleICE(ice []*signalv1.IceServer) []*signalv1.IceServer {
	if c.platform != "windows" || c.cloudflareTLS || len(ice) != 1 {
		return ice
	}
	s := ice[0]
	if len(s.Urls) != 3 || s.Urls[2] != "turns:turn.cloudflare.com:443?transport=tcp" {
		return ice
	}
	return []*signalv1.IceServer{{Urls: s.Urls[:2], Username: s.Username, Credential: s.Credential}}
}

func (h *Hub) handleForwardSDP(conn *clientConn, sdp *signalv1.SessionDescription) {
	peerConn := h.lookupPeerForActiveSession(sdp.GetSessionId(), conn)
	if peerConn == nil {
		return
	}
	if n := len(sdp.GetDesktopSignature()); n != 0 && n != ed25519.SignatureSize {
		return
	}
	rawSDP := sdp.GetSdp()
	if h.tamperSDP {
		rawSDP = tamperSDPFingerprint(rawSDP)
	}
	peerConn.send(&signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_Sdp{
			Sdp: &signalv1.SessionDescription{
				SessionId: sdp.GetSessionId(),
				Type:      sdp.GetType(),
				Sdp:       rawSDP, DesktopSignature: sdp.GetDesktopSignature(),
			},
		},
	})
}

func (h *Hub) handleForwardICE(conn *clientConn, ice *signalv1.IceCandidate) {
	peerConn := h.lookupPeerForActiveSession(ice.GetSessionId(), conn)
	if peerConn == nil {
		return
	}
	peerConn.send(&signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_Ice{
			Ice: &signalv1.IceCandidate{
				SessionId:     ice.GetSessionId(),
				Candidate:     ice.GetCandidate(),
				SdpMid:        ice.GetSdpMid(),
				SdpMLineIndex: ice.GetSdpMLineIndex(),
			},
		},
	})
}

func (h *Hub) handleAuthFailureReport(ctx context.Context, conn *clientConn, rep *signalv1.AuthFailureReport) {
	sid := rep.GetSessionId()
	h.mu.RLock()
	sess := h.liveByID[sid]
	validHost := sess != nil && sess.host == conn.deviceID
	userID := ""
	if sess != nil {
		userID = sess.userID
	}
	h.mu.RUnlock()
	if !validHost || h.sessions == nil {
		return
	}
	_ = h.sessions.Audit(ctx, userID, conn.deviceID, "session_auth_failure", map[string]any{
		"session_id":           sid,
		"consecutive_failures": rep.GetConsecutiveFailures(),
	})
}

func (h *Hub) lookupPeerForActiveSession(sessionID string, sender *clientConn) *clientConn {
	senderDeviceID := sender.deviceID
	h.mu.RLock()
	defer h.mu.RUnlock()
	sess := h.liveByID[sessionID]
	if sess == nil || !sess.accepted || h.byDevice[senderDeviceID] != sender || (sess.lease != nil && len(sess.lease.missing) > 0) {
		return nil
	}
	var peerID string
	switch senderDeviceID {
	case sess.controller:
		peerID = sess.host
	case sess.host:
		peerID = sess.controller
	default:
		return nil
	}
	return h.byDevice[peerID]
}

func (h *Hub) endDeviceSessions(ctx context.Context, deviceID string, reason signalv1.EndReason) {
	h.mu.RLock()
	var ids []string
	for id, sess := range h.liveByID {
		if sess.controller == deviceID || sess.host == deviceID {
			ids = append(ids, id)
		}
	}
	h.mu.RUnlock()
	for _, id := range ids {
		h.endSession(ctx, id, reason, deviceID)
	}
}

func (h *Hub) endSession(ctx context.Context, sessionID string, reason signalv1.EndReason, senderDeviceID string) {
	h.mu.Lock()
	sess := h.liveByID[sessionID]
	if sess == nil {
		h.mu.Unlock()
		return
	}
	if senderDeviceID != "" && senderDeviceID != sess.controller && senderDeviceID != sess.host {
		h.mu.Unlock()
		return
	}
	h.endLocked(ctx, sess, reason, senderDeviceID)
}

// Consumes h.mu. All I/O and notifications happen after releasing it.
func (h *Hub) endLocked(ctx context.Context, sess *liveSession, reason signalv1.EndReason, senderDeviceID string) {
	sessionID := sess.id
	delete(h.liveByID, sessionID)
	grant := sess.grant
	sess.grant = nil
	if sess.timer != nil {
		sess.timer.Stop()
	}
	ctrlConn := h.byDevice[sess.controller]
	hostConn := h.byDevice[sess.host]
	h.mu.Unlock()

	if grant != nil {
		h.releaseGrant(grant)
	}
	h.revokeTURN(sess.turnUsername)
	if h.cache != nil && sess.lease != nil && !sess.releasePending {
		_ = h.cache.Del(ctx, continuityPrefix+sessionID).Err()
	}
	if h.sessions != nil {
		_ = h.sessions.EndSession(ctx, sessionID, endReasonToDB(reason))
	}
	if ctrlConn != nil && ctrlConn.deviceID != senderDeviceID {
		h.sendSessionEnded(ctrlConn, sessionID, reason)
	}
	if hostConn != nil && hostConn.deviceID != senderDeviceID {
		h.sendSessionEnded(hostConn, sessionID, reason)
	}
}

func (h *Hub) revokeTURN(username string) {
	revoker, ok := h.turn.(turnRevoker)
	if !ok || username == "" {
		return
	}
	// Closing a WebSocket cancels its request; revocation must outlive it.
	go func() {
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		if err := revoker.Revoke(ctx, username); err != nil {
			h.log.Warn("TURN credential revocation failed", "error", err)
		}
	}()
}

func (h *Hub) sendSessionEnded(conn *clientConn, sessionID string, reason signalv1.EndReason) {
	conn.send(&signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_SessionEnded{
			SessionEnded: &signalv1.SessionEnded{SessionId: sessionID, Reason: reason},
		},
	})
}

func (h *Hub) sendErrorClose(ctx context.Context, ws *websocket.Conn, code signalv1.ErrorCode, text string) {
	_ = writeProto(ctx, ws, &signalv1.ServerMessage{
		Payload: &signalv1.ServerMessage_Error{Error: &signalv1.ServerError{Code: code, Message: text}},
	})
	_ = ws.Close(websocket.StatusPolicyViolation, text)
}

func readProto(ctx context.Context, ws *websocket.Conn) (*signalv1.ClientMessage, error) {
	typ, data, err := ws.Read(ctx)
	if err != nil {
		return nil, err
	}
	if typ != websocket.MessageBinary {
		return nil, errors.New("signal: expected binary websocket frame")
	}
	var msg signalv1.ClientMessage
	if err := proto.Unmarshal(data, &msg); err != nil {
		return nil, err
	}
	return &msg, nil
}

func writeProto(ctx context.Context, ws *websocket.Conn, msg *signalv1.ServerMessage) error {
	data, err := proto.Marshal(msg)
	if err != nil {
		return err
	}
	return ws.Write(ctx, websocket.MessageBinary, data)
}
