package main

import (
	"testing"
	"time"
)

const (
	startedVoteRoomHash uint32 = 0x49d68451
	startedAnyMapHash   uint32 = 0x00597977
	ascensionHash       uint32 = 0xef3be7a8
	startedAscension    uint32 = 0x511a6c5a
)

// expectMatch searches and checks the host and the label of the best result.
func (s *statusScenario) expectMatch(player *identity, search uint32, host *identity, label uint32) {
	s.t.Helper()
	sessions := s.state.findSessionsFor(player, matchmakingFindCriteria{mapHash: search, hasMapHash: true, hasMode: true, mode: 1, hasLimit: true, limit: 50})
	if host == nil {
		if len(sessions) != 0 {
			s.t.Fatalf("found the room of %d", sessions[0].owner.userID)
		}
		return
	}
	if len(sessions) == 0 {
		s.t.Fatal("found no room")
	}
	if got := sessions[0]; got.owner != host.principal || got.descriptor.gameA != label || got.descriptor.gameD != label {
		s.t.Fatalf("found the room of %d with label %08x/%08x", got.owner.userID, got.descriptor.gameA, got.descriptor.gameD)
	}
}

func (s *statusScenario) join(player, host *identity) {
	s.state.noteJoinMessage(player, host.principal)
	s.state.recordJoinAttempt(string(s.rooms[host]), player)
}

// start plays a match from the lobby on. Guests of a map vote do not search for
// the label of the host's room.
func (s *statusScenario) start(host *identity, label, startedLabel uint32, guests ...*identity) {
	s.publish(host, label)
	for _, guest := range guests {
		s.search(guest, matchmakingAnyMapHash)
		s.join(guest, host)
	}
	s.wait(30)
	s.remove(host)
	s.wait(6)
	s.publish(host, startedLabel)
	s.wait(60)
}

func (s *statusScenario) disconnect(player *identity) {
	s.state.unregisterLobby(player, s.state.lobbyConnections[player.userID].connection)
	s.state.registerLobby(player, &lobbyConnection{connectedAt: s.now})
}

func TestReconnectChecksDoNotHideTheMatch(t *testing.T) {
	s := newStatusScenario(t)
	host, guest := s.player(1), s.player(2)
	s.start(host, kinoHash, startedKinoHash, guest)
	for check := 0; check < 300; check++ {
		s.expectMatch(guest, startedKinoHash, host, startedKinoHash)
		s.now = s.now.Add(200 * time.Millisecond)
	}
	if failures := len(host.principal.failedGuests); failures != 0 {
		t.Fatalf("the checks counted as %d failed joins", failures)
	}
	// A failed join does not hide the only match either.
	s.join(guest, host)
	s.wait(2)
	s.expectMatch(guest, startedKinoHash, host, startedKinoHash)
	if failures := len(host.principal.failedGuests); failures != 1 {
		t.Fatalf("a failed join counted %d times", failures)
	}
}

func TestReconnectDoesNotChangeOtherSearches(t *testing.T) {
	s := newStatusScenario(t)
	host, other := s.player(1), s.player(2)
	s.start(host, kinoHash, startedKinoHash)
	s.expectMatch(other, kinoHash, host, kinoHash)
	s.wait(1)
	s.expectMatch(other, kinoHash, nil, 0) // the join failed
	s.wait(20)
	s.expectMatch(other, ascensionHash, nil, 0)
	s.expectMatch(other, startedAscension, nil, 0)
}

func TestReconnectSendsVitaALabelThatItKnows(t *testing.T) {
	for _, test := range []struct {
		client     clientVersion
		kino, vote uint32
	}{
		{clientVersion{clientPlatformVita, 1}, kinoHash, matchmakingVoteRoomHash},
		{clientVersion{clientPlatformVita, 2}, kinoHash, matchmakingVoteRoomHash},
		{clientVersion{clientPlatformVita, 3}, startedKinoHash, startedVoteRoomHash},
		{clientVersion{}, startedKinoHash, startedVoteRoomHash},
	} {
		s := newStatusScenario(t)
		host, guest, voteHost := s.player(1), s.player(2), s.player(3)
		guest.principal.client = test.client
		s.publish(host, startedKinoHash) // as a guest that took over
		s.publish(voteHost, startedVoteRoomHash)
		s.expectMatch(guest, startedKinoHash, host, test.kino)
		s.expectMatch(guest, startedVoteRoomHash, voteHost, test.vote)
	}
}

func TestReconnectFindsTheMatchUnderAnotherLabel(t *testing.T) {
	s := newStatusScenario(t)
	stranger, host, guest, next := s.player(1), s.player(2), s.player(3), s.player(4)
	s.start(stranger, ascensionHash, startedAscension)
	s.start(host, kinoHash, startedKinoHash, next, guest)
	s.expectMatch(guest, startedAnyMapHash, host, startedKinoHash)

	// The host's connection breaks, so a guest of the map vote takes over.
	s.disconnect(host)
	s.publish(next, startedAnyMapHash)
	s.expectMatch(guest, startedAnyMapHash, next, startedAnyMapHash)
	s.expectMatch(host, startedKinoHash, next, startedAnyMapHash)

	// The match ends, and its host opens another room.
	s.remove(next)
	s.expectMatch(host, startedKinoHash, nil, 0)
	s.search(next, kinoHash)
	s.wait(8)
	s.publish(next, matchmakingVoteRoomHash)
	s.remove(next)
	s.publish(next, startedVoteRoomHash)
	s.expectMatch(host, startedKinoHash, nil, 0)
	s.expectMatch(guest, startedAnyMapHash, nil, 0)
}

func TestReconnectPrefersTheOwnMatchAndThenRunningOnes(t *testing.T) {
	s := newStatusScenario(t)
	lobby, stranger, host, guest, other := s.player(1), s.player(2), s.player(3), s.player(4), s.player(5)
	s.search(lobby, startedKinoHash) // found none, so it waits for the others
	s.publish(lobby, startedKinoHash)
	s.start(stranger, kinoHash, startedKinoHash)
	s.start(host, kinoHash, startedKinoHash, guest)
	s.expectMatch(guest, startedKinoHash, host, startedKinoHash)

	s.expectMatch(other, startedKinoHash, stranger, startedKinoHash)
	s.join(other, stranger)
	s.wait(2)
	s.expectMatch(other, startedKinoHash, host, startedKinoHash)
	s.remove(stranger)
	s.remove(host)
	s.expectMatch(other, startedKinoHash, lobby, startedKinoHash)
}

func TestReconnectFindsMatchesOnMapsOfMods(t *testing.T) {
	const mod, startedMod = 0xacf1d971, 0x9ba389a3
	s := newStatusScenario(t)
	host, guest := s.player(1), s.player(2)
	s.start(host, mod, startedMod, guest)
	s.expectMatch(guest, startedMod, host, startedMod)
	s.expectMatch(guest, startedMod, host, startedMod)
}
