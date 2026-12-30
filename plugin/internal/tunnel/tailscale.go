package tunnel

import (
	"context"
	"encoding/json"
	"os/exec"
	"regexp"
	"strings"
	"time"
)

type TailscaleStatus struct {
	Installed    bool   `json:"installed"`
	Connected    bool   `json:"connected"`
	DNSName      string `json:"dns_name,omitempty"`
	FunnelActive bool   `json:"funnel_active"`
	GadgetURL    string `json:"gadget_url,omitempty"`
	Guide        string `json:"guide"`
	Command      string `json:"command,omitempty"`
}

type CloudflareStatus struct {
	Installed bool   `json:"installed"`
	Guide     string `json:"guide"`
}

type tailscaleState struct {
	BackendState string `json:"BackendState"`
	Self         struct {
		DNSName string `json:"DNSName"`
	} `json:"Self"`
}

var funnelURLPattern = regexp.MustCompile(`https://[a-zA-Z0-9.-]+\.ts\.net(?::(?:443|8443|10000))?`)

// Detect is read-only. It never enables Funnel or changes Tailscale state.
func Detect(ctx context.Context) TailscaleStatus {
	status := TailscaleStatus{
		Guide: "Install Tailscale, sign in, and return here to check the connection.",
	}
	path, err := exec.LookPath("tailscale")
	if err != nil {
		return status
	}
	status.Installed = true

	commandCtx, cancel := context.WithTimeout(ctx, 4*time.Second)
	defer cancel()
	output, err := exec.CommandContext(commandCtx, path, "status", "--json").Output()
	if err != nil {
		status.Guide = "Tailscale is installed but is not reporting a connected session. Open Tailscale and finish sign-in."
		return status
	}
	var state tailscaleState
	if json.Unmarshal(output, &state) != nil {
		status.Guide = "Tailscale responded with an unsupported status format. Update Tailscale, then check again."
		return status
	}
	status.Connected = strings.EqualFold(state.BackendState, "Running")
	status.DNSName = strings.TrimSuffix(strings.TrimSpace(state.Self.DNSName), ".")
	if !status.Connected {
		status.Guide = "Tailscale is installed but disconnected. Open Tailscale and finish sign-in."
		return status
	}

	status.Guide = "Tailscale is connected. The gadget needs a reachable HTTPS endpoint. Funnel exposes this plugin to the public internet, so enable it only after reviewing the exposure and your tailnet policy."
	// Detection runs in control mode. Its port and the example agent must stay private.
	statusText, err := exec.CommandContext(commandCtx, path, "funnel", "status").CombinedOutput()
	if err != nil {
		return status
	}
	match := funnelURLPattern.FindString(string(statusText))
	if match == "" {
		return status
	}
	status.FunnelActive = true
	status.Guide = "A Funnel URL was detected. Verify the exact /gadget route to the authenticated voice listener before using it. Never expose the control API or the example agent."
	return status
}

// DetectCloudflare only checks for the CLI. It does not log in, create a
// tunnel, change DNS, or expose the local service.
func DetectCloudflare() CloudflareStatus {
	_, err := exec.LookPath("cloudflared")
	if err != nil {
		return CloudflareStatus{
			Guide: "If Tailscale cannot provide a reachable route, install cloudflared and configure a tunnel and DNS name in your own Cloudflare account.",
		}
	}
	return CloudflareStatus{
		Installed: true,
		Guide:     "cloudflared is installed. Sign in to your own Cloudflare account and configure a tunnel and DNS route to this hub; this check has not changed either service.",
	}
}
