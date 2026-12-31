package main

import (
	"encoding/binary"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func connectForStatus(state *serverState, userID uint64, client clientVersion) *identity {
	player := &identity{
		userID:    userID,
		principal: &principal{userID: userID, client: client, platform: client.platform},
		username:  "LocalPlayer",
		source:    "198.51.100.77",
	}
	state.registerLobby(player, &lobbyConnection{connectedAt: state.now()})
	return player
}

const (
	kinoHash        uint32 = 0x7c998956
	startedKinoHash uint32 = 0x1b13d6c8
)

// statusScenario plays the messages of several games.
type statusScenario struct {
	t     *testing.T
	state *serverState
	now   time.Time
	rooms map[*identity][]byte
}

func newStatusScenario(t *testing.T) *statusScenario {
	s := &statusScenario{t: t, state: newServerState(0, nil), now: time.Unix(1_800_000_000, 0), rooms: map[*identity][]byte{}}
	s.state.now = func() time.Time { return s.now }
	return s
}

func (s *statusScenario) player(userID uint64) *identity {
	player := connectForStatus(s.state, userID, clientVersion{})
	s.state.identities = append(s.state.identities, player)
	return player
}

func (s *statusScenario) wait(seconds int) { s.now = s.now.Add(time.Duration(seconds) * time.Second) }

func (s *statusScenario) search(player *identity, label uint32) {
	s.state.findSessionsFor(player, matchmakingFindCriteria{mapHash: label, hasMapHash: true, hasMode: true, mode: 1, hasLimit: true, limit: 50})
}

func (s *statusScenario) publish(player *identity, label uint32) {
	sessionID, err := s.state.createSession(player, matchmakingDescriptor{
		baseB: 4, gameA: label, gameD: label, gameB: 1, gameE: 1, playerName: fmt.Sprintf("Player%d", player.userID),
	})
	if err != nil {
		s.t.Fatal(err)
	}
	s.rooms[player] = sessionID
}

func (s *statusScenario) remove(player *identity) { s.state.deleteSession(player, s.rooms[player]) }

func (s *statusScenario) expect(want string) {
	s.t.Helper()
	got := []string{}
	for _, room := range s.state.publicStatus().Rooms {
		state := "waiting"
		if room.InProgress {
			state = "playing"
		}
		names := []string{room.Host.Name}
		for _, guest := range room.Guests {
			names = append(names, guest.Name)
		}
		got = append(got, fmt.Sprintf("%s %s %s", room.Map, state, strings.Join(names, "+")))
	}
	if strings.Join(got, "; ") != want {
		s.t.Fatalf("rooms=%q want=%q", strings.Join(got, "; "), want)
	}
}

func TestPublicStatusHasNoPrivateData(t *testing.T) {
	state := newServerState(0, nil)
	host := connectForStatus(state, 0xabcdef0123456789, clientVersion{clientPlatformVita, 2})
	if _, err := state.createSession(host, matchmakingDescriptor{
		commonAddress: make([]byte, legacyAddressSize), baseB: 4, gameA: kinoHash, playerName: "Host",
	}); err != nil {
		t.Fatal(err)
	}
	status := state.publicStatus()
	if len(status.Players) != 1 || status.Players[0].publicIdentity != (publicIdentity{Name: "Host", Platform: "vita"}) {
		t.Fatalf("players=%+v", status.Players)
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
}

func TestStatusMarksOutdatedPlayers(t *testing.T) {
	s := newStatusScenario(t)
	host, guest := s.player(1), s.player(2)
	expect := func(when string, hostOutdated, guestOutdated bool) {
		t.Helper()
		status := s.state.publicStatus()
		got := map[string]bool{}
		for _, player := range status.Players {
			got[player.Name] = player.Outdated
		}
		if len(got) != 2 || got["Player1"] != hostOutdated || got["LocalPlayer"] != guestOutdated {
			t.Errorf("%s: players=%+v", when, status.Players)
		}
		if room := status.Rooms[0]; room.Host.Outdated != hostOutdated || len(room.Guests) != 1 || room.Guests[0].Outdated != guestOutdated {
			t.Errorf("%s: room=%+v", when, room)
		}
	}
	s.publish(host, kinoHash)
	s.state.noteJoinMessage(guest, host.principal)
	s.wait(5)
	expect("before the login reports", false, false)
	s.state.recordLoginReport(host, loginReportEvent, make([]byte, loginReportSize))
	s.state.recordLoginReport(guest, 0x41, make([]byte, loginReportSize)) // the oldest release with a version
	expect("after the login reports", true, false)
	s.state.recordLoginReport(host, 0x81, make([]byte, loginReportSizeIOS64))
	expect("after the host updated", false, false)

	report := make([]byte, loginReportSize)
	binary.LittleEndian.PutUint32(report[loginReportOSVersion:], 36<<16)
	s.state.recordLoginReport(host, loginReportEvent, report)
	expect("after the host installed the original Android release", true, false)
	if room := s.state.publicStatus().Rooms[0]; room.Host.Platform != "android" || room.Guests[0].Platform != "vita" {
		t.Errorf("platforms: %+v", room)
	}
}

func TestStatusFollowsAMatch(t *testing.T) {
	s := newStatusScenario(t)
	host, guest, other := s.player(1), s.player(2), s.player(3)
	s.search(host, kinoHash)
	s.publish(host, kinoHash)
	s.state.noteJoinMessage(guest, host.principal)
	s.wait(2)
	s.expect("Kino waiting Player1") // the join can still fail
	s.wait(3)
	s.expect("Kino waiting Player1+LocalPlayer")
	s.state.noteJoinMessage(other, host.principal)
	s.wait(2)
	s.search(other, kinoHash)
	s.wait(5)
	s.expect("Kino waiting Player1+LocalPlayer")

	s.remove(host)
	s.expect("")
	s.wait(10)
	s.publish(host, startedKinoHash)
	s.expect("Kino playing Player1+LocalPlayer")

	// The host leaves and the guest takes over.
	s.state.unregisterLobby(host, s.state.lobbyConnections[host.userID].connection)
	s.publish(guest, startedKinoHash)
	s.expect("Kino playing Player2")

	// It returns to the menu and opens another room.
	s.remove(guest)
	s.search(guest, kinoHash)
	s.wait(8)
	s.publish(guest, kinoHash)
	s.expect("Kino waiting Player2")
}

func TestStatusMovesTheOtherGuestsToTheNextHost(t *testing.T) {
	s := newStatusScenario(t)
	host, next, other := s.player(1), s.player(2), s.player(3)
	s.publish(host, kinoHash)
	s.state.noteJoinMessage(next, host.principal)
	s.state.noteJoinMessage(other, host.principal)
	s.wait(30)
	s.remove(host)
	s.publish(next, kinoHash)
	s.expect("Kino waiting Player2+LocalPlayer")
}

func TestStatusIgnoresAFailedJoinToARunningMatch(t *testing.T) {
	s := newStatusScenario(t)
	host, guest := s.player(1), s.player(2)
	s.publish(host, startedKinoHash)
	s.search(guest, matchmakingAnyMapHash)
	s.state.noteJoinMessage(guest, host.principal)
	s.wait(2) // the game opens its own room without another search
	s.publish(guest, matchmakingVoteRoomHash)
	s.expect("Kino playing Player1; Map vote waiting Player2")
}

func TestStatusTellsAReconnectRoomFromAMatch(t *testing.T) {
	s := newStatusScenario(t)
	player := s.player(1)
	s.search(player, startedKinoHash)
	s.publish(player, startedKinoHash)
	s.expect("Kino waiting Player1")
	s.remove(player)
	s.publish(player, startedKinoHash)
	s.expect("Kino playing Player1")
}

func TestStatusNamesRooms(t *testing.T) {
	const mod, startedMod = 0xacf1d971, 0x9ba389a3
	for _, test := range []struct {
		labels []uint32
		want   string
	}{
		{[]uint32{matchmakingVoteRoomHash}, "Map vote waiting Player1"},
		{[]uint32{matchmakingAnyMapHash}, "Map vote waiting Player1"},
		{[]uint32{matchmakingVoteRoomHash, 0x49d68451}, "Voted map playing Player1"},
		{[]uint32{0x00597977}, "Voted map playing Player1"},
		{[]uint32{mod}, "Custom map (acf1d971) waiting Player1"},
		{[]uint32{mod, startedMod}, "Custom map (acf1d971) playing Player1"},
	} {
		s := newStatusScenario(t)
		player := s.player(1)
		for _, label := range test.labels {
			s.publish(player, label)
		}
		s.expect(test.want)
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
