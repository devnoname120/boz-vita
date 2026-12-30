package main

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func connectForStatus(state *serverState, userID uint64, client clientVersion) *identity {
	player := &identity{
		userID:    userID,
		principal: &principal{userID: userID, client: client},
		username:  "LocalPlayer",
		source:    "198.51.100.77",
	}
	state.registerLobby(player, &lobbyConnection{connectedAt: state.now()})
	return player
}

func TestPublicStatusShowsRoomsAndGuests(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Unix(1_800_000_000, 0)
	state.now = func() time.Time { return now }
	host := connectForStatus(state, 0xabcdef0123456789, clientVersion{clientPlatformVita, 2})
	guest := connectForStatus(state, 2, clientVersion{clientPlatformIOS, 1})
	connectForStatus(state, 3, clientVersion{})
	descriptor := matchmakingDescriptor{
		commonAddress: make([]byte, legacyAddressSize), baseB: 4, gameA: 0x7c998956, gameB: 1,
		playerID: 99, playerName: "Host", gameE: 1,
	}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	state.recordJoinAttempt(string(sessionID), guest)

	status := state.publicStatus()
	if len(status.Rooms) != 1 || len(status.Players) != 3 {
		t.Fatalf("status=%+v", status)
	}
	room := status.Rooms[0]
	if room.Host != (publicIdentity{"Host", "vita"}) || room.Map != "Kino" || room.Players != 2 || room.InProgress ||
		len(room.Guests) != 1 || room.Guests[0].Platform != "ios" {
		t.Fatalf("room=%+v", room)
	}
	contents, err := json.Marshal(status)
	if err != nil {
		t.Fatal(err)
	}
	for _, private := range []string{"198.51.100.77", "abcdef0123456789", "12379813738877118345"} {
		if strings.Contains(string(contents), private) {
			t.Fatalf("status contains %s: %s", private, contents)
		}
	}

	// The match starts: the host deletes its room and publishes it again.
	now = now.Add(20 * time.Second)
	state.deleteSession(host, sessionID)
	if _, err = state.createSession(host, descriptor); err != nil {
		t.Fatal(err)
	}
	room = state.publicStatus().Rooms[0]
	if !room.InProgress || len(room.Guests) != 1 {
		t.Fatalf("active room=%+v", room)
	}

	// A guest that searches again has left.
	state.findSessionsFor(guest, matchmakingFindCriteria{hasMode: true, mode: 1, hasLimit: true, limit: 50})
	if room = state.publicStatus().Rooms[0]; len(room.Guests) != 0 {
		t.Fatalf("guest stayed in room=%+v", room)
	}
}

func TestPublicStatusForgetsGuestsOfAnEarlierRoom(t *testing.T) {
	state := newServerState(0, nil)
	host := connectForStatus(state, 1, clientVersion{})
	guest := connectForStatus(state, 2, clientVersion{})
	descriptor := matchmakingDescriptor{baseB: 4, gameA: 0x1b13d6c8, gameB: 1, gameE: 1}
	sessionID, _ := state.createSession(host, descriptor)
	state.recordJoinAttempt(string(sessionID), guest)
	state.deleteSession(host, sessionID)
	state.findSessionsFor(host, matchmakingFindCriteria{hasMode: true, mode: 1, hasLimit: true, limit: 50})
	if _, err := state.createSession(host, descriptor); err != nil {
		t.Fatal(err)
	}
	if room := state.publicStatus().Rooms[0]; len(room.Guests) != 0 || room.Players != 1 || room.Map != "Custom map (1b13d6c8)" {
		t.Fatalf("room=%+v", room)
	}
}

func TestWriteStatusFileReplacesTheFile(t *testing.T) {
	directory := t.TempDir()
	path := filepath.Join(directory, "status.json")
	for index := 0; index < 2; index++ {
		if err := writeStatusFile(path, newServerState(0, nil).publicStatus()); err != nil {
			t.Fatal(err)
		}
	}
	contents, err := os.ReadFile(path)
	if err != nil || !strings.Contains(string(contents), `"players":[],"rooms":[]`) {
		t.Fatalf("contents=%s err=%v", contents, err)
	}
	entries, _ := os.ReadDir(directory)
	info, _ := os.Stat(path)
	if len(entries) != 1 || info.Mode().Perm() != 0o644 {
		t.Fatalf("entries=%v mode=%v", entries, info.Mode())
	}
}

func TestPublicStatusFollowsAMatchToItsNextHost(t *testing.T) {
	state := newServerState(0, nil)
	host := connectForStatus(state, 1, clientVersion{})
	next := connectForStatus(state, 2, clientVersion{})
	other := connectForStatus(state, 3, clientVersion{})
	room := func(name string) matchmakingDescriptor {
		return matchmakingDescriptor{baseB: 4, gameA: 0x7c998956, gameB: 1, gameE: 1, playerName: name}
	}
	sessionID, _ := state.createSession(host, room("Host"))
	state.recordJoinAttempt(string(sessionID), next)
	state.recordJoinAttempt(string(sessionID), other)
	state.deleteSession(host, sessionID)
	if _, err := state.createSession(host, room("Host")); err != nil {
		t.Fatal(err)
	}
	state.unregisterLobby(host, state.lobbyConnections[host.userID].connection)
	if _, err := state.createSession(next, room("Next")); err != nil {
		t.Fatal(err)
	}
	status := state.publicStatus()
	if len(status.Rooms) != 1 {
		t.Fatalf("rooms=%+v", status.Rooms)
	}
	if got := status.Rooms[0]; !got.InProgress || got.Host.Name != "Next" || len(got.Guests) != 1 || got.Players != 2 {
		t.Fatalf("room=%+v", got)
	}

	// The same player opens a new room after a search.
	state.findSessionsFor(next, matchmakingFindCriteria{hasMode: true, mode: 1, hasLimit: true, limit: 50})
	if _, err := state.createSession(next, room("Next")); err != nil {
		t.Fatal(err)
	}
	if got := state.publicStatus().Rooms[0]; got.InProgress || len(got.Guests) != 0 {
		t.Fatalf("new room=%+v", got)
	}
}
