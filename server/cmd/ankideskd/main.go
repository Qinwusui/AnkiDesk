// Command ankideskd is the AnkiDesk backend: REST API, signaling and relay.
//
// Usage:
//
//	ankideskd [serve]   run the server (default)
//	ankideskd migrate   apply pending database migrations and exit
//	ankideskd relayctl   manage the local pilot allowlist
//	ankideskd turn-usage check|once|watch|status   observe Cloudflare TURN egress
package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	ossignal "os/signal"
	"syscall"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/captcha"
	"github.com/Qinwusui/AnkiDesk/server/internal/config"
	"github.com/Qinwusui/AnkiDesk/server/internal/device"
	"github.com/Qinwusui/AnkiDesk/server/internal/httpapi"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/presence"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/Qinwusui/AnkiDesk/server/internal/relaybudget"
	"github.com/Qinwusui/AnkiDesk/server/internal/signal"
	"github.com/Qinwusui/AnkiDesk/server/internal/store"
	"github.com/Qinwusui/AnkiDesk/server/internal/turnsrv"
	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

const (
	migrateTimeout = 2 * time.Minute
	accessTokenTTL = 10 * time.Minute
)

// version is set at build time with -ldflags "-X main.version=...".
var version = "dev"

func main() {
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, "ankideskd:", err)
		os.Exit(1)
	}
}

func run(args []string) error {
	command := "serve"
	if len(args) > 0 {
		command = args[0]
	}
	if command == "turn-usage" || command == "relayctl" {
		ctx, stop := ossignal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
		defer stop()
		if command == "relayctl" {
			return relayctl(ctx, args[1:], os.Getenv, os.Stdout)
		}
		return turnusage.Command(ctx, args[1:], os.Getenv, os.Stdout)
	}
	if command != "serve" && command != "migrate" {
		return fmt.Errorf("unknown command %q, expected serve or migrate", command)
	}

	cfg, err := config.Load(os.Getenv)
	if err != nil {
		return err
	}
	logger := slog.New(slog.NewJSONHandler(os.Stdout, &slog.HandlerOptions{Level: cfg.LogLevel}))
	slog.SetDefault(logger)

	if command == "migrate" {
		return migrate(cfg, logger)
	}
	return serve(cfg, logger)
}

func migrate(cfg config.Config, logger *slog.Logger) error {
	ctx, cancel := context.WithTimeout(context.Background(), migrateTimeout)
	defer cancel()

	applied, err := store.Migrate(ctx, cfg.DatabaseURL)
	if err != nil {
		return err
	}
	logger.Info("database schema is up to date", "migrationsApplied", applied)
	return nil
}

func serve(cfg config.Config, logger *slog.Logger) error {
	ctx, stop := ossignal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()

	st, err := store.Open(ctx, cfg.DatabaseURL, cfg.RedisURL)
	if err != nil {
		return err
	}
	defer st.Close()

	pres := presence.NewRedisStore(st.Redis)
	limiter := ratelimit.NewRedisLimiter(st.Redis)
	captchaSvc := captcha.NewService(captcha.NewRedisStore(st.Redis), limiter)
	accounts, err := account.New(account.Config{
		Pool:     st.DB,
		Hasher:   auth.DefaultPasswordHasher(),
		Tokens:   auth.NewTokenManager(cfg.JWTPrivateKey, accessTokenTTL),
		Mail:     selectMailer(cfg, logger),
		Limiter:  limiter,
		Captcha:  captchaSvc,
		Presence: pres,
		Logger:   logger,
	})
	if err != nil {
		return err
	}
	devices := device.New(st.DB, pres, logger)

	var hub *signal.Hub
	var turnSrv *turnsrv.Server
	var turnIssuer signal.TURNIssuer
	var budget signal.RelayBudget
	if cfg.CloudflareTURNKeyID != "" {
		turnIssuer, err = turnsrv.NewCloudflare(cfg.CloudflareTURNKeyID, cfg.CloudflareTURNToken)
		if err != nil {
			return err
		}
		if cfg.RelayAccount != "" {
			budget = relaybudget.New(st.DB, cfg.RelayAccount, cfg.RelayAnchor)
			logger.Info("Cloudflare TURN budget enforced; default verified account access")
		} else {
			logger.Warn("Cloudflare TURN direct-only: no relay budget enabled")
		}
	} else if cfg.TURNExternalAddr != "" {
		issuer, err := turnsrv.NewIssuer(cfg.TURNExternalAddr, cfg.TURNSecret)
		if err != nil {
			return err
		}
		if err := issuer.SetTLSOrigin(cfg.TURNTLSOrigin); err != nil {
			return err
		}
		turnIssuer = issuer
	} else if cfg.TURNAddr != "off" {
		turnSrv, err = turnsrv.Start(turnsrv.Config{
			ListenAddr:      cfg.TURNAddr,
			PublicIP:        cfg.TURNPublicIP,
			RelayMin:        cfg.TURNRelayMin,
			RelayMax:        cfg.TURNRelayMax,
			Secret:          cfg.TURNSecret,
			IsSessionActive: func(id string) bool { return hub != nil && hub.IsSessionAccepted(id) },
			Logger:          logger,
		})
		if err != nil {
			return err
		}
		defer func() { _ = turnSrv.Close() }()
		turnIssuer = turnSrv
		logger.Info("turn server listening", "addr", cfg.TURNAddr, "public_ip", turnSrv.PublicIP(), "port", turnSrv.Port())
	}

	hub = signal.NewHub(signal.Config{
		ContinuityCache: st.Redis,
		Accounts:        accounts,
		Devices:         devices,
		TURN:            turnIssuer,
		RelayBudget:     budget,
		DirectOnly:      cfg.CloudflareTURNKeyID != "" && budget == nil,
		Sessions:        signal.NewPGStore(st.DB),
		Limiter:         limiter,
		TamperSDP:       cfg.TestTamperSDPFingerprint,
		Logger:          logger,
	})
	if err := hub.RestoreContinuity(ctx); err != nil {
		return fmt.Errorf("restore signaling leases: %w", err)
	}
	if budget != nil {
		workerCtx, cancel := context.WithCancel(ctx)
		done := make(chan struct{})
		go func() { defer close(done); hub.RunRelayBudget(workerCtx) }()
		defer func() { cancel(); <-done }()
	}
	devices.SetOnChange(hub.NotifyDeviceChanged)
	accounts.SetOnDeviceDeleted(hub.NotifyDeviceChanged)
	if cfg.TURNControlAddr != "" {
		control := &http.Server{Addr: cfg.TURNControlAddr,
			Handler:           turnsrv.SessionHandler(cfg.TURNControlToken, hub.IsSessionAccepted),
			ReadHeaderTimeout: 2 * time.Second, ReadTimeout: 2 * time.Second,
			WriteTimeout: 2 * time.Second, IdleTimeout: 15 * time.Second, MaxHeaderBytes: 4096}
		listener, err := (&net.ListenConfig{}).Listen(ctx, "tcp", cfg.TURNControlAddr)
		if err != nil {
			return fmt.Errorf("TURN control listen: %w", err)
		}
		defer func() { _ = control.Close() }()
		go func() {
			if err := control.Serve(listener); err != nil && !errors.Is(err, http.ErrServerClosed) {
				logger.Error("TURN control stopped")
				stop()
			}
		}()
	}

	srv := &http.Server{
		Addr: cfg.HTTPAddr,
		Handler: httpapi.NewRouter(httpapi.Deps{
			Logger:         logger,
			Version:        version,
			Ready:          st.Ready,
			Accounts:       accounts,
			Captcha:        captchaSvc,
			Devices:        devices,
			Signal:         hub,
			TrustedProxies: cfg.TrustedProxies,
		}),
		ReadHeaderTimeout: 10 * time.Second,
	}
	errc := make(chan error, 1)
	go func() { errc <- srv.ListenAndServe() }()
	logger.Info("listening", "addr", cfg.HTTPAddr, "version", version)

	select {
	case err := <-errc:
		return err
	case <-ctx.Done():
	}

	logger.Info("shutting down")
	shutdownCtx, cancel := context.WithTimeout(context.Background(), cfg.ShutdownTimeout)
	defer cancel()
	if err := srv.Shutdown(shutdownCtx); err != nil {
		return fmt.Errorf("shutdown: %w", err)
	}
	if err := <-errc; err != nil && !errors.Is(err, http.ErrServerClosed) {
		return err
	}
	return nil
}

func selectMailer(cfg config.Config, logger *slog.Logger) mail.Sender {
	if cfg.SMTPAddr == "" {
		return mail.LogSender{Logger: logger}
	}
	return mail.SMTPSender{
		Addr:     cfg.SMTPAddr,
		From:     cfg.SMTPFrom,
		Username: cfg.SMTPUser,
		Password: cfg.SMTPPassword,
	}
}
