package httpapi

import (
	"context"
	"errors"
	"log/slog"
	"net/http"
	"net/netip"

	"github.com/go-chi/chi/v5"

	"github.com/Qinwusui/AnkiDesk/server/internal/device"
)

// DeviceService is the subset of device.Service required by HTTP handlers.
type DeviceService interface {
	Register(ctx context.Context, userID string, in device.RegisterInput) (device.View, error)
	List(ctx context.Context, userID string) ([]device.View, error)
	Heartbeat(ctx context.Context, userID, deviceID string) error
	Offline(ctx context.Context, userID, deviceID string) error
	Revoke(ctx context.Context, userID, deviceID string, ip netip.Addr) error
	RotateConnectCode(ctx context.Context, userID, deviceID string, ip netip.Addr) (device.View, error)
	SetAllowCodeConnect(ctx context.Context, userID, deviceID string, allow bool, ip netip.Addr) (device.View, error)
}

type deviceRoutes struct {
	auth AccountService
	svc  DeviceService
	log  *slog.Logger
}

func mountDeviceRoutes(r chi.Router, authSvc AccountService, svc DeviceService, logger *slog.Logger) {
	h := deviceRoutes{auth: authSvc, svc: svc, log: logger}
	r.Route("/devices", func(r chi.Router) {
		r.Get("/", h.list)
		r.Post("/", h.register)
		r.Post("/{deviceID}/heartbeat", h.heartbeat)
		r.Post("/{deviceID}/offline", h.offline)
		r.Post("/{deviceID}/connect-code/rotate", h.rotateConnectCode)
		r.Patch("/{deviceID}/connect-code", h.updateConnectCode)
		r.Delete("/{deviceID}", h.revoke)
	})
}

type registerDeviceRequest struct {
	Name      string `json:"name"`
	Platform  string `json:"platform"`
	PublicKey string `json:"public_key"`
}

type listDevicesResponse struct {
	Devices []device.View `json:"devices"`
}

func (h deviceRoutes) list(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	devices, err := h.svc.List(r.Context(), user.ID)
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, listDevicesResponse{Devices: devices})
}

func (h deviceRoutes) register(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	var req registerDeviceRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	view, err := h.svc.Register(r.Context(), user.ID, device.RegisterInput{
		Name:      req.Name,
		Platform:  req.Platform,
		PublicKey: req.PublicKey,
		IP:        clientIP(r),
	})
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, view)
}

func (h deviceRoutes) heartbeat(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	if err := h.svc.Heartbeat(r.Context(), user.ID, chi.URLParam(r, "deviceID")); err != nil {
		h.fail(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (h deviceRoutes) offline(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	if err := h.svc.Offline(r.Context(), user.ID, chi.URLParam(r, "deviceID")); err != nil {
		h.fail(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

type updateConnectCodeRequest struct {
	AllowCodeConnect *bool `json:"allow_code_connect"`
}

func (h deviceRoutes) rotateConnectCode(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	view, err := h.svc.RotateConnectCode(r.Context(), user.ID, chi.URLParam(r, "deviceID"), clientIP(r))
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, view)
}

func (h deviceRoutes) updateConnectCode(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	var req updateConnectCodeRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	if req.AllowCodeConnect == nil {
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_input", Message: "allow_code_connect is required", Field: "allow_code_connect"})
		return
	}
	view, err := h.svc.SetAllowCodeConnect(r.Context(), user.ID, chi.URLParam(r, "deviceID"), *req.AllowCodeConnect, clientIP(r))
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, view)
}

func (h deviceRoutes) revoke(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.auth, h.log)
	if !ok {
		return
	}
	if err := h.svc.Revoke(r.Context(), user.ID, chi.URLParam(r, "deviceID"), clientIP(r)); err != nil {
		h.fail(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (h deviceRoutes) fail(w http.ResponseWriter, r *http.Request, err error) {
	var input *device.InputError
	switch {
	case errors.As(err, &input):
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_input", Message: input.Message, Field: input.Field})
	case errors.Is(err, device.ErrNotFound):
		writeError(w, http.StatusNotFound, errorBody{Code: "device_not_found", Message: "device not found"})
	default:
		failServiceError(w, r, h.log, err)
	}
}
