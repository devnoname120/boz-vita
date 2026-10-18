package main

import (
	"os"
	"strings"
	"testing"
)

func TestComposeDeploymentsEnableVerboseLoggingAndOneGigabyteRetention(t *testing.T) {
	tests := []struct {
		path             string
		wantLogConsumers int
	}{
		{"compose.yml", 1},
		{"primary/compose.yml", 2},
		{"secondary/compose.yml", 2},
	}
	for _, test := range tests {
		t.Run(test.path, func(t *testing.T) {
			contents, err := os.ReadFile(test.path)
			if os.IsNotExist(err) {
				t.Skip("Compose deployment files are not copied into the container build stage")
			}
			if err != nil {
				t.Fatal(err)
			}
			text := string(contents)
			if strings.Count(text, "- --verbose") != 1 {
				t.Fatalf("expected one verbose server command in %s", test.path)
			}
			if got := strings.Count(text, "max-size: 100m"); got != test.wantLogConsumers {
				t.Fatalf("max-size entries=%d want=%d in %s", got, test.wantLogConsumers, test.path)
			}
			if got := strings.Count(text, `max-file: "10"`); got != test.wantLogConsumers {
				t.Fatalf("max-file entries=%d want=%d in %s", got, test.wantLogConsumers, test.path)
			}
		})
	}
}
