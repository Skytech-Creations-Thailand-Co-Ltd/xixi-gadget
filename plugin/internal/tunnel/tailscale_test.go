package tunnel

import (
	"context"
	"os"
	"path/filepath"
	"runtime"
	"testing"
)

func TestUnverifiedFunnelDoesNotPublishDeviceRoute(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("uses a POSIX shell stub")
	}
	d := t.TempDir()
	script := `#!/bin/sh
case "$1" in
status) echo '{"BackendState":"Running"}' ;;
funnel) echo 'https://example.ts.net' ;;
*) exit 1 ;;
esac
`
	if err := os.WriteFile(filepath.Join(d, "tailscale"), []byte(script), 0700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", d)
	s := Detect(context.Background())
	if !s.Connected || !s.FunnelActive || s.GadgetURL != "" || s.Command != "" {
		t.Fatalf("unexpected advice: %+v", s)
	}
}
