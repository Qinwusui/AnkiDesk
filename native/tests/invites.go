// Isolated lab device using the Go backend's generated protobuf, not the
// C++ client codec. Proves the lab tray agent never grants a pending request.
package main

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"encoding/json"
	"errors"
	"fmt"
	"github.com/coder/websocket"
	"github.com/google/uuid"
	"google.golang.org/protobuf/proto"
	"io"
	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"net/http"
	"net/url"
	"os"
	"time"
)

func main() {
	if err := exercise(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
func exercise() error {
	var config struct{ Origin, Token, Target string }
	if err := json.NewDecoder(io.LimitReader(os.Stdin, 65536)).Decode(&config); err != nil {
		return errors.New("missing configuration")
	}
	u, err := url.Parse(config.Origin)
	if err != nil || u.Scheme != "https" || u.Hostname() != "127.0.0.1" || u.User != nil || u.Port() == "" || u.Path != "" {
		return errors.New("lab only")
	}
	ca, err := os.ReadFile("ca.pem")
	roots := x509.NewCertPool()
	if err != nil || !roots.AppendCertsFromPEM(ca) {
		return errors.New("missing lab CA")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 12*time.Second)
	defer cancel()
	client := &http.Client{Transport: &http.Transport{TLSClientConfig: &tls.Config{RootCAs: roots, MinVersion: tls.VersionTLS12}}, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	defer client.CloseIdleConnections()
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		return err
	}
	body, _ := json.Marshal(map[string]any{"name": "Lab invite observer", "public_key": pub, "platform": "macos"})
	req, err := http.NewRequestWithContext(ctx, "POST", config.Origin+"/v1/devices", bytes.NewReader(body))
	if err != nil {
		return err
	}
	req.Header.Set("Authorization", "Bearer "+config.Token)
	req.Header.Set("Content-Type", "application/json")
	resp, err := client.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	var device struct{ ID string }
	if resp.StatusCode != 200 || json.NewDecoder(resp.Body).Decode(&device) != nil || device.ID == "" {
		return errors.New("device registration failed")
	}
	conn, _, err := websocket.Dial(ctx, "wss://"+u.Host+"/v1/signal", &websocket.DialOptions{HTTPClient: client})
	if err != nil {
		return err
	}
	defer conn.CloseNow()
	read := func() (*pb.ServerMessage, error) {
		kind, data, e := conn.Read(ctx)
		if e != nil || kind != websocket.MessageBinary {
			return nil, errors.New("no binary reply")
		}
		msg := new(pb.ServerMessage)
		return msg, proto.Unmarshal(data, msg)
	}
	send := func(msg *pb.ClientMessage) error {
		b, e := proto.Marshal(msg)
		if e != nil {
			return e
		}
		return conn.Write(ctx, websocket.MessageBinary, b)
	}
	hello, e := read()
	if e != nil || len(hello.GetChallenge().GetNonce()) != 32 {
		return errors.New("missing challenge")
	}
	e = send(&pb.ClientMessage{Payload: &pb.ClientMessage_Hello{Hello: &pb.Hello{AccessToken: config.Token, DeviceId: device.ID, NonceSignature: ed25519.Sign(priv, hello.GetChallenge().Nonce)}}})
	if e != nil {
		return e
	}
	ack, e := read()
	if e != nil || ack.GetHelloAck() == nil {
		return errors.New("missing ack")
	}
	for _, kind := range []string{"remote", "file"} {
		sid := uuid.NewString()
		m := new(pb.ClientMessage)
		if kind == "remote" {
			m.Payload = &pb.ClientMessage_ConnectRequest{ConnectRequest: &pb.ConnectRequest{SessionId: sid, TargetDeviceId: config.Target, SupportsAccountAuth: true}}
		} else {
			m.Payload = &pb.ClientMessage_TransferRequest{TransferRequest: &pb.TransferRequest{SessionId: sid, TargetDeviceId: config.Target, Route: 1}}
		}
		if err = send(m); err != nil {
			return err
		}
		reply, e := read()
		if e != nil || reply.GetSessionEnded().GetSessionId() != sid || reply.GetSessionEnded().GetReason() != pb.EndReason_END_REASON_REJECTED {
			return errors.New(kind + " should be rejected")
		}
		fmt.Println(kind, "invitation rejected")
	}
	return nil
}
