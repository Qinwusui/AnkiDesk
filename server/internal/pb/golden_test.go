package pb_test

import (
	"encoding/hex"
	"testing"

	"google.golang.org/protobuf/proto"

	signalv1 "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
)

// pingGolden is the wire encoding of ClientMessage{ping: Ping{nonce: 7}}.
// The Kotlin test in clients/core/proto asserts the same bytes.
const pingGolden = "12020807"

func TestClientPingGolden(t *testing.T) {
	msg := &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_Ping{Ping: &signalv1.Ping{Nonce: 7}},
	}
	b, err := proto.MarshalOptions{Deterministic: true}.Marshal(msg)
	if err != nil {
		t.Fatal(err)
	}
	if got := hex.EncodeToString(b); got != pingGolden {
		t.Fatalf("encoded %s, want %s", got, pingGolden)
	}

	var back signalv1.ClientMessage
	if err := proto.Unmarshal(b, &back); err != nil {
		t.Fatal(err)
	}
	if back.GetPing().GetNonce() != 7 {
		t.Fatalf("decoded nonce %d, want 7", back.GetPing().GetNonce())
	}
}
