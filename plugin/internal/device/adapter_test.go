package device

import (
	"os"
	"path/filepath"
	"testing"
)

func TestNativeExecutable(t *testing.T) {
	p, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	if _, err = newVoiceCommand(p); err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	file := filepath.Join(dir, "not-executable.txt")
	if err = os.WriteFile(file, []byte("test"), 0600); err != nil {
		t.Fatal(err)
	}
	for _, bad := range []string{dir, file, ""} {
		if _, err = newVoiceCommand(bad); err == nil {
			t.Fatal(bad)
		}
	}
}
