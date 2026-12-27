package signal

import (
	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/google/uuid"
	"testing"
)

// The signaling layer only negotiates whether an account grant is available.
// Neither the password nor any PAKE value is present in these messages.
func TestPasswordCannotFallBackToAccountSecret(t *testing.T) {
	for _, mode := range []string{"explicit", "required", "manual", "mobile"} {
		t.Run(mode, func(t *testing.T) {
			u := uuid.NewString()
			d := newStubDevices()
			h := NewHub(Config{Devices: d})
			ctx := t.Context()
			add := func() *clientConn {
				id := d.add(u, "fixture")
				rec, _ := d.LookupActiveForUser(ctx, u, id)
				c := &clientConn{userID: u, deviceID: id, signingKey: rec.PublicKey, continuity: true, out: make(chan []byte, 10)}
				h.byDevice[id] = c
				return c
			}
			a, b := add(), add()
			sid := uuid.NewString()
			signed := mode != "mobile"
			h.handleConnectRequest(ctx, a, &pb.ConnectRequest{SessionId: sid, TargetDeviceId: b.deviceID, SupportsAccountAuth: mode != "explicit", SignedDesktopOffer: signed})
			t.Cleanup(func() { h.endSession(ctx, sid, pb.EndReason_END_REASON_PEER_CLOSED, "") })
			invite := readQueued(t, b).GetIncomingConnect()
			if invite.GetPasswordRequested() != (mode == "explicit") || invite.GetControllerDeviceId() != a.deviceID || (len(invite.GetControllerSigningKey()) == 32) != signed {
				t.Fatal("policy hint or device binding")
			}
			var nonce []byte
			if signed {
				nonce = make([]byte, 32)
				nonce[0] = 1
			}
			h.handleConnectResponse(ctx, b, &pb.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: mode == "explicit" || mode == "manual", DesktopChallenge: nonce})
			for _, c := range []*clientConn{a, b} {
				ready := readQueued(t, c).GetSessionReady()
				if ready.GetSessionId() != sid || (len(ready.GetContinuityProof()) == 32) != signed || (len(ready.GetAccountSessionSecret()) == 32) != (mode == "manual") || string(ready.GetDesktopChallenge()) != string(nonce) {
					t.Fatal("credential mode mismatch")
				}
			}
		})
	}
}
