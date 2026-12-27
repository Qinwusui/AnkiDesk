// Command testpeer is a headless WebRTC peer built on pion. It lets the AnkiDesk
// clients be tested without a second real client: it answers offers posted to
// /offer, echoes data channel messages and counts the media packets it receives.
package main

import (
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"os"
	"slices"
	"sync"
	"time"

	"github.com/pion/webrtc/v4"
)

const (
	maxOfferBytes = 1 << 20
	gatherTimeout = 15 * time.Second
)

type trackStats struct {
	MimeType string `json:"mimeType"`
	Packets  int    `json:"packets"`
	Bytes    int    `json:"bytes"`
}

type stats struct {
	ConnectionState string       `json:"connectionState"`
	DataMessages    int          `json:"dataMessages"`
	Tracks          []trackStats `json:"tracks"`
}

type peer struct {
	mu    sync.Mutex
	stats stats
	// conns keeps every answered connection alive for the lifetime of the process.
	conns []*webrtc.PeerConnection
}

func main() {
	listen := flag.String("listen", "127.0.0.1:8791", "address of the control HTTP endpoint")
	flag.Parse()

	p := &peer{}
	mux := http.NewServeMux()
	mux.HandleFunc("POST /offer", p.handleOffer)
	mux.HandleFunc("GET /stats", p.handleStats)

	srv := &http.Server{Addr: *listen, Handler: mux, ReadHeaderTimeout: 10 * time.Second}
	slog.Info("testpeer listening", "addr", *listen)
	if err := srv.ListenAndServe(); err != nil && !errors.Is(err, http.ErrServerClosed) {
		slog.Error("server stopped", "err", err)
		os.Exit(1)
	}
}

// handleOffer takes an SDP offer as the request body and returns the SDP answer,
// with all ICE candidates already included.
func (p *peer) handleOffer(w http.ResponseWriter, r *http.Request) {
	body, err := io.ReadAll(io.LimitReader(r.Body, maxOfferBytes))
	if err != nil {
		http.Error(w, "reading offer: "+err.Error(), http.StatusBadRequest)
		return
	}
	answer, err := p.answer(r.Context(), string(body))
	if err != nil {
		slog.Warn("offer rejected", "err", err)
		http.Error(w, err.Error(), http.StatusUnprocessableEntity)
		return
	}
	w.Header().Set("Content-Type", "application/sdp")
	_, _ = io.WriteString(w, answer)
}

func (p *peer) handleStats(w http.ResponseWriter, _ *http.Request) {
	p.mu.Lock()
	snapshot := p.stats
	snapshot.Tracks = slices.Clone(p.stats.Tracks)
	p.mu.Unlock()

	w.Header().Set("Content-Type", "application/json")
	_ = json.NewEncoder(w).Encode(snapshot)
}

func (p *peer) answer(ctx context.Context, offer string) (string, error) {
	pc, err := webrtc.NewPeerConnection(webrtc.Configuration{})
	if err != nil {
		return "", fmt.Errorf("creating peer connection: %w", err)
	}
	p.watch(pc)

	sdp, err := negotiate(ctx, pc, offer)
	if err != nil {
		_ = pc.Close()
		return "", err
	}
	p.mu.Lock()
	p.conns = append(p.conns, pc)
	p.mu.Unlock()
	return sdp, nil
}

// watch registers the handlers that echo data and count media.
func (p *peer) watch(pc *webrtc.PeerConnection) {
	pc.OnConnectionStateChange(func(state webrtc.PeerConnectionState) {
		slog.Info("connection state", "state", state.String())
		p.mu.Lock()
		p.stats.ConnectionState = state.String()
		p.mu.Unlock()
	})

	pc.OnDataChannel(func(dc *webrtc.DataChannel) {
		slog.Info("data channel", "label", dc.Label())
		dc.OnMessage(func(msg webrtc.DataChannelMessage) {
			p.mu.Lock()
			p.stats.DataMessages++
			p.mu.Unlock()

			var err error
			if msg.IsString {
				err = dc.SendText(string(msg.Data))
			} else {
				err = dc.Send(msg.Data)
			}
			if err != nil {
				slog.Warn("echo failed", "err", err)
			}
		})
	})

	pc.OnTrack(func(track *webrtc.TrackRemote, _ *webrtc.RTPReceiver) {
		slog.Info("track", "mimeType", track.Codec().MimeType)
		p.mu.Lock()
		index := len(p.stats.Tracks)
		p.stats.Tracks = append(p.stats.Tracks, trackStats{MimeType: track.Codec().MimeType})
		p.mu.Unlock()

		for {
			packet, _, err := track.ReadRTP()
			if err != nil {
				return
			}
			p.mu.Lock()
			p.stats.Tracks[index].Packets++
			p.stats.Tracks[index].Bytes += len(packet.Payload)
			p.mu.Unlock()
		}
	})
}

// negotiate applies the offer and returns an answer that carries every candidate.
func negotiate(ctx context.Context, pc *webrtc.PeerConnection, offer string) (string, error) {
	if err := pc.SetRemoteDescription(webrtc.SessionDescription{Type: webrtc.SDPTypeOffer, SDP: offer}); err != nil {
		return "", fmt.Errorf("applying offer: %w", err)
	}
	answer, err := pc.CreateAnswer(nil)
	if err != nil {
		return "", fmt.Errorf("creating answer: %w", err)
	}
	gathered := webrtc.GatheringCompletePromise(pc)
	if err := pc.SetLocalDescription(answer); err != nil {
		return "", fmt.Errorf("applying answer: %w", err)
	}

	select {
	case <-gathered:
	case <-ctx.Done():
		return "", ctx.Err()
	case <-time.After(gatherTimeout):
		return "", errors.New("gathering ICE candidates timed out")
	}
	return pc.LocalDescription().SDP, nil
}
