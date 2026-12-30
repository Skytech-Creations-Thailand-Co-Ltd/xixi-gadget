package hub

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"strings"
	"sync"
	"time"

	"github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/plugin/internal/tunnel"
)

const maxTurnBytes = 64 * 1024

type AgentConfig struct {
	Endpoint string `json:"endpoint"`
	Name     string `json:"name"`
}

type Status struct {
	State      string `json:"state"`
	AgentName  string `json:"agent_name,omitempty"`
	AgentURL   string `json:"agent_url,omitempty"`
	TurnActive bool   `json:"turn_active"`
	Audio      string `json:"audio_provider"`
	TTS        string `json:"tts_provider"`
}

type TurnRequest struct {
	ID   string `json:"id"`
	Text string `json:"text"`
}

// Hub owns the outbound connection to the selected agent. The local control
// API can change the selection, but agent turn traffic is always hub initiated.
type Hub struct {
	mu        sync.RWMutex
	turnMu    sync.Mutex
	agent     *AgentConfig
	http      *http.Client
	audioName string
	ttsName   string
}

func New() *Hub {
	return &Hub{
		http: &http.Client{
			Timeout: 0,
			CheckRedirect: func(_ *http.Request, _ []*http.Request) error {
				return http.ErrUseLastResponse
			},
		},
		audioName: "not-configured",
		ttsName:   "not-configured",
	}
}

func (h *Hub) SetAgent(cfg AgentConfig) error {
	parsed, err := url.Parse(strings.TrimSpace(cfg.Endpoint))
	if err != nil || parsed == nil || parsed.Scheme != "http" || parsed.Hostname() == "" {
		return errors.New("agent endpoint must be an http:// loopback URL")
	}
	if parsed.User != nil || parsed.RawQuery != "" || parsed.Fragment != "" {
		return errors.New("agent endpoint cannot contain credentials, query, or fragment")
	}
	if !isLoopbackHost(parsed.Hostname()) {
		return errors.New("agent endpoint must resolve to localhost or a loopback IP")
	}
	if cfg.Name == "" {
		cfg.Name = "local-agent"
	}
	cfg.Endpoint = strings.TrimRight(parsed.String(), "/")
	if !h.turnMu.TryLock() {
		return errors.New("cannot switch agent while a turn is active")
	}
	defer h.turnMu.Unlock()
	h.mu.Lock()
	defer h.mu.Unlock()
	copy := cfg
	h.agent = &copy
	return nil
}

func (h *Hub) ClearAgent() error {
	if !h.turnMu.TryLock() {
		return errors.New("cannot disconnect agent while a turn is active")
	}
	defer h.turnMu.Unlock()
	h.mu.Lock()
	defer h.mu.Unlock()
	h.agent = nil
	return nil
}

func (h *Hub) Status() Status {
	h.mu.RLock()
	defer h.mu.RUnlock()
	s := Status{State: "empty", Audio: h.audioName, TTS: h.ttsName}
	if h.agent != nil {
		s.State = "configured"
		s.AgentName = h.agent.Name
		s.AgentURL = h.agent.Endpoint
	}
	s.TurnActive = h.turnInProgress()
	return s
}

func (h *Hub) turnInProgress() bool {
	if h.turnMu.TryLock() {
		h.turnMu.Unlock()
		return false
	}
	return true
}

func isLoopbackHost(host string) bool {
	if strings.EqualFold(host, "localhost") {
		return true
	}
	ip := net.ParseIP(host)
	return ip != nil && ip.IsLoopback()
}

func (h *Hub) Handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusNoContent)
	})
	mux.HandleFunc("GET /v1/status", func(w http.ResponseWriter, _ *http.Request) {
		writeJSON(w, http.StatusOK, h.Status())
	})
	mux.HandleFunc("PUT /v1/agent", h.handleSetAgent)
	mux.HandleFunc("DELETE /v1/agent", func(w http.ResponseWriter, _ *http.Request) {
		if err := h.ClearAgent(); err != nil {
			http.Error(w, err.Error(), http.StatusConflict)
			return
		}
		w.WriteHeader(http.StatusNoContent)
	})
	mux.HandleFunc("POST /v1/turns", h.handleTurn)
	mux.HandleFunc("GET /v1/tunnel/tailscale", func(w http.ResponseWriter, r *http.Request) {
		writeJSON(w, http.StatusOK, tunnel.Detect(r.Context()))
	})
	mux.HandleFunc("GET /v1/tunnel/cloudflare", func(w http.ResponseWriter, _ *http.Request) {
		writeJSON(w, http.StatusOK, tunnel.DetectCloudflare())
	})
	return loopbackOnly(mux)
}

func loopbackOnly(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		host, _, err := net.SplitHostPort(r.RemoteAddr)
		if err != nil || !isLoopbackHost(host) {
			http.Error(w, "local control API only", http.StatusForbidden)
			return
		}
		next.ServeHTTP(w, r)
	})
}

func (h *Hub) handleSetAgent(w http.ResponseWriter, r *http.Request) {
	r.Body = http.MaxBytesReader(w, r.Body, 8*1024)
	var cfg AgentConfig
	if err := json.NewDecoder(r.Body).Decode(&cfg); err != nil {
		http.Error(w, "invalid agent configuration", http.StatusBadRequest)
		return
	}
	if err := h.SetAgent(cfg); err != nil {
		if strings.Contains(err.Error(), "turn is active") {
			http.Error(w, err.Error(), http.StatusConflict)
		} else {
			http.Error(w, err.Error(), http.StatusBadRequest)
		}
		return
	}
	writeJSON(w, http.StatusOK, h.Status())
}

func (h *Hub) handleTurn(w http.ResponseWriter, r *http.Request) {
	r.Body = http.MaxBytesReader(w, r.Body, maxTurnBytes)
	var turn TurnRequest
	if err := json.NewDecoder(r.Body).Decode(&turn); err != nil || strings.TrimSpace(turn.Text) == "" || strings.TrimSpace(turn.ID) == "" {
		http.Error(w, "turn requires non-empty id and text", http.StatusBadRequest)
		return
	}
	if !h.turnMu.TryLock() {
		http.Error(w, "agent slot busy", http.StatusConflict)
		return
	}
	defer h.turnMu.Unlock()

	h.mu.RLock()
	var agent *AgentConfig
	if h.agent != nil {
		copy := *h.agent
		agent = &copy
	}
	h.mu.RUnlock()
	if agent == nil {
		http.Error(w, "no agent endpoint configured", http.StatusServiceUnavailable)
		return
	}
	committed, err := h.forwardTurn(r.Context(), w, *agent, turn)
	if err != nil {
		if !committed {
			http.Error(w, err.Error(), http.StatusBadGateway)
		}
	}
}

func (h *Hub) forwardTurn(ctx context.Context, w http.ResponseWriter, agent AgentConfig, turn TurnRequest) (bool, error) {
	payload, err := json.Marshal(turn)
	if err != nil {
		return false, err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, agent.Endpoint+"/v1/turns", strings.NewReader(string(payload)))
	if err != nil {
		return false, err
	}
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("Accept", "text/event-stream, text/plain")
	resp, err := h.http.Do(req)
	if err != nil {
		return false, fmt.Errorf("agent request failed: %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		body, _ := io.ReadAll(io.LimitReader(resp.Body, 4096))
		return false, fmt.Errorf("agent returned %s: %s", resp.Status, strings.TrimSpace(string(body)))
	}
	contentType := resp.Header.Get("Content-Type")
	if contentType == "" {
		contentType = "text/plain; charset=utf-8"
	}
	w.Header().Set("Content-Type", contentType)
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(http.StatusOK)
	flusher, _ := w.(http.Flusher)
	buf := make([]byte, 4096)
	for {
		if err := ctx.Err(); err != nil {
			return true, err
		}
		n, readErr := resp.Body.Read(buf)
		if n > 0 {
			if _, err := w.Write(buf[:n]); err != nil {
				return true, err
			}
			if flusher != nil {
				flusher.Flush()
			}
		}
		if readErr == io.EOF {
			return true, nil
		}
		if readErr != nil {
			return true, readErr
		}
	}
}

func writeJSON(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(value)
}

func Serve(ctx context.Context, addr string) error {
	listener, err := net.Listen("tcp", addr)
	if err != nil {
		return err
	}
	defer listener.Close()
	server := &http.Server{Handler: New().Handler(), ReadHeaderTimeout: 5 * time.Second}
	go func() {
		<-ctx.Done()
		shutdownCtx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
		defer cancel()
		_ = server.Shutdown(shutdownCtx)
	}()
	return server.Serve(listener)
}
