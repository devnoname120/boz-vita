package main

import (
	"bytes"
	"log"
	"strings"
	"testing"
	"time"
)

func captureServerLog(t *testing.T) *bytes.Buffer {
	t.Helper()
	var output bytes.Buffer
	previous := serverLog
	serverLog = &serverLogger{base: log.New(&output, "", 0)}
	t.Cleanup(func() {
		serverLog = previous
	})
	return &output
}

func TestFormatReasonCountsIsStable(t *testing.T) {
	got := formatReasonCounts(map[string]int{
		"roster_full": 2,
		"cooldown":    1,
	})
	if got != "cooldown:1,roster_full:2" {
		t.Fatalf("reason counts=%q", got)
	}
	if got := formatReasonCounts(nil); got != "none" {
		t.Fatalf("empty reason counts=%q", got)
	}
}

func TestJoinLifecycleLogging(t *testing.T) {
	output := captureServerLog(t)
	state := newServerState(0, nil)
	now := time.Unix(1_700_000_000, 0)
	state.now = func() time.Time { return now }

	host, err := state.createIdentityForSource(0x101, "198.51.100.1")
	if err != nil {
		t.Fatal(err)
	}
	host.setName("Host")
	guest, err := state.createIdentityForSource(0x202, "198.51.100.2")
	if err != nil {
		t.Fatal(err)
	}
	guest.setName("Guest")
	expiringGuest, err := state.createIdentityForSource(0x303, "198.51.100.3")
	if err != nil {
		t.Fatal(err)
	}
	retryingGuest, err := state.createIdentityForSource(0x404, "198.51.100.4")
	if err != nil {
		t.Fatal(err)
	}

	state.registerLobby(host, &lobbyConnection{})
	descriptor := matchmakingDescriptor{
		baseB:      4,
		gameA:      0x7c998956,
		gameB:      1,
		playerID:   host.userID,
		playerName: host.name(),
		gameD:      0x7c998956,
		gameE:      1,
	}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{
		limit:      50,
		hasLimit:   true,
		mapHash:    descriptor.gameA,
		hasMapHash: true,
		mode:       descriptor.mode(),
		hasMode:    true,
	}

	if sessions := state.findSessionsFor(guest, criteria); len(sessions) != 1 {
		t.Fatalf("guest offer count=%d", len(sessions))
	}
	state.recordJoinAttempt(string(sessionID), guest)
	updated := descriptor
	updated.gameB = 2
	if err := state.updateSession(host, sessionID, updated); err != nil {
		t.Fatal(err)
	}

	state.recordJoinAttempt(string(sessionID), expiringGuest)
	now = now.Add(joinAttemptTTL + time.Millisecond)
	if sessions := state.findSessionsFor(guest, criteria); len(sessions) != 1 {
		t.Fatalf("post-expiration offer count=%d", len(sessions))
	}

	if sessions := state.findSessionsFor(retryingGuest, criteria); len(sessions) != 1 {
		t.Fatalf("retrying guest offer count=%d", len(sessions))
	}
	state.recordJoinAttempt(string(sessionID), retryingGuest)
	now = now.Add(time.Second)
	state.findSessionsFor(retryingGuest, criteria)

	if !state.deleteSession(host, sessionID) {
		t.Fatal("host could not delete session")
	}

	logs := output.String()
	for _, want := range []string{
		"matchmaking offer joiner=0000000000000202",
		"join reservation created joiner=0000000000000202",
		"join reservation confirmed joiner=0000000000000202",
		"join reservation expired joiner=0000000000000303",
		"join reservation released joiner=0000000000000404",
		"join failed joiner=0000000000000404",
		"session removed session=0100000000000000",
		"reason=explicit_delete",
	} {
		if !strings.Contains(logs, want) {
			t.Errorf("missing log %q in:\n%s", want, logs)
		}
	}
}
