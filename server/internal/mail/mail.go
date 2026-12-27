// Package mail sends account verification and security notices.
package mail

import (
	"context"
	"crypto/tls"
	"fmt"
	"log/slog"
	"net"
	"net/smtp"
	"strings"
)

// Message is a plain-text email.
type Message struct {
	To      string
	Subject string
	Body    string
}

// Sender delivers an email message.
type Sender interface {
	Send(ctx context.Context, m Message) error
}

// LogSender writes verification emails to the server log when SMTP is not configured.
type LogSender struct {
	Logger *slog.Logger
}

// Send logs the email content at info level.
func (s LogSender) Send(ctx context.Context, m Message) error {
	logger := s.Logger
	if logger == nil {
		logger = slog.Default()
	}
	logger.InfoContext(ctx, "mail not sent: SMTP not configured", "to", m.To, "subject", m.Subject, "body", m.Body)
	return nil
}

// SMTPSender delivers email over SMTP with STARTTLS when supported by the server.
type SMTPSender struct {
	Addr     string
	From     string
	Username string
	Password string
}

// Send connects to the configured SMTP relay and sends m.
func (s SMTPSender) Send(ctx context.Context, m Message) error {
	host, _, err := net.SplitHostPort(s.Addr)
	if err != nil {
		return fmt.Errorf("mail: invalid smtp address: %w", err)
	}
	dialer := net.Dialer{}
	conn, err := dialer.DialContext(ctx, "tcp", s.Addr)
	if err != nil {
		return fmt.Errorf("mail: dialing smtp: %w", err)
	}
	client, err := smtp.NewClient(conn, host)
	if err != nil {
		_ = conn.Close()
		return fmt.Errorf("mail: creating smtp client: %w", err)
	}
	defer func() { _ = client.Close() }()

	if ok, _ := client.Extension("STARTTLS"); ok {
		if err := client.StartTLS(&tls.Config{ServerName: host, MinVersion: tls.VersionTLS12}); err != nil {
			return fmt.Errorf("mail: starttls: %w", err)
		}
	}
	if s.Username != "" {
		if err := client.Auth(smtp.PlainAuth("", s.Username, s.Password, host)); err != nil {
			return fmt.Errorf("mail: smtp auth: %w", err)
		}
	}
	if err := client.Mail(s.From); err != nil {
		return fmt.Errorf("mail: MAIL FROM: %w", err)
	}
	if err := client.Rcpt(m.To); err != nil {
		return fmt.Errorf("mail: RCPT TO: %w", err)
	}
	wc, err := client.Data()
	if err != nil {
		return fmt.Errorf("mail: DATA: %w", err)
	}
	cleanSubj := strings.NewReplacer("\r", "", "\n", "").Replace(m.Subject)
	raw := "From: " + s.From + "\r\nTo: " + m.To + "\r\nSubject: " + cleanSubj +
		"\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\n" + m.Body + "\r\n"
	if _, err := wc.Write([]byte(raw)); err != nil {
		_ = wc.Close()
		return fmt.Errorf("mail: writing body: %w", err)
	}
	if err := wc.Close(); err != nil {
		return fmt.Errorf("mail: closing data: %w", err)
	}
	return client.Quit()
}
