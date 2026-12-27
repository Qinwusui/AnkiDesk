package account

import (
	netmail "net/mail"
	"strings"
	"unicode/utf8"
)

const (
	maxEmailBytes    = 254
	minPasswordRunes = 8
	maxPasswordBytes = 256
)

func normalizeEmail(in string) (string, error) {
	email := strings.TrimSpace(in)
	invalid := &InputError{Field: "email", Message: "enter a valid email address"}
	if email == "" || len(email) > maxEmailBytes || strings.ContainsAny(email, " \t\r\n") {
		return "", invalid
	}
	addr, err := netmail.ParseAddress(email)
	if err != nil || addr.Address != email || addr.Name != "" {
		return "", invalid
	}
	return email, nil
}

func validatePassword(password string) error {
	if utf8.RuneCountInString(password) < minPasswordRunes {
		return &InputError{Field: "password", Message: "the password must have at least 8 characters"}
	}
	if len(password) > maxPasswordBytes {
		return &InputError{Field: "password", Message: "the password is too long"}
	}
	return nil
}

func normalizeLocale(in string) string {
	if strings.HasPrefix(strings.ToLower(strings.TrimSpace(in)), "zh") {
		return "zh-CN"
	}
	return "en"
}
