package main

import (
	"fmt"
	"time"
)

// The game never reports its rooms' states. See "Room Lifecycle" in
// docs/multiplayer-protocol.md for the rules that this file relies on.
const (
	// A guest tries to join for two seconds and searches again every second. If
	// it stays silent for longer, it is in the room.
	joinSilence = 4 * time.Second
	// "s_" in front of a map name changes the hash by this much, times 33 to the
	// power of the name's length.
	startedPrefixDelta = 0x00597977 - matchmakingAnyMapHash
	maxMapNameLength   = 32
)

// isStartedLabel reports whether label is the hash of "s_" and the name that
// base is the hash of. It works for the maps of mods, whose names are unknown.
func isStartedLabel(label, base uint32) bool {
	delta := startedPrefixDelta
	for length := 0; length <= maxMapNameLength; length++ {
		if label-base == delta {
			return true
		}
		delta *= 33
	}
	return false
}

// startedLabelBase returns the hash without the "s_".
func startedLabelBase(label uint32, candidates ...uint32) (uint32, bool) {
	for _, candidate := range candidates {
		if candidate != 0 && isStartedLabel(label, candidate) {
			return candidate, true
		}
	}
	for candidate := range mapNames {
		if isStartedLabel(label, candidate) {
			return candidate, true
		}
	}
	return label, false
}

// playerStatus is what the messages of a player show about its room.
type playerStatus struct {
	playerName string
	label      uint32 // of the last published room, without "s_"
	started    bool   // the last published room is a running match

	searchedLabel uint32 // of the last search, as sent
	searched      bool   // a search came after the last published room
	joinedHost    *principal
	joinedAt      time.Time

	match *principal // host of the last match that the player was in
}

func (p *playerStatus) noteSearch(label uint32, now time.Time) {
	if p.joinedHost != nil && p.isGuestOf(p.joinedHost, now) && p.joinedHost.status.started {
		p.match = p.joinedHost
	}
	p.searchedLabel = label
	p.searched = true
	p.joinedHost = nil
}

func (p *playerStatus) isGuestOf(host *principal, now time.Time) bool {
	return p.joinedHost == host && now.Sub(p.joinedAt) >= joinSilence
}

func (p *playerStatus) mapName() string {
	switch p.label {
	case matchmakingVoteRoomHash, matchmakingAnyMapHash, 0:
		if p.started {
			return "Voted map"
		}
		return "Map vote"
	}
	if name, known := mapNames[p.label]; known {
		return name
	}
	return fmt.Sprintf("Custom map (%08x)", p.label)
}

// noteJoinMessage remembers the room that a player tries to join. The game also
// joins when the server does not list the room anymore.
func (s *serverState) noteJoinMessage(guest *identity, host *principal) {
	if guest.principal == nil || host == nil || guest.principal == host {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	guest.principal.status.joinedHost = host
	guest.principal.status.joinedAt = s.now()
}

// notePublishedRoomLocked must run before the server changes the descriptor.
func (s *serverState) notePublishedRoomLocked(owner *principal, descriptor matchmakingDescriptor, now time.Time) {
	status := &owner.status
	if descriptor.playerName != "" {
		// The player ID of a descriptor is always zero, so do not compare it.
		status.playerName = descriptor.playerName
	}
	previousHost := status.joinedHost
	if previousHost != nil && now.Sub(status.joinedAt) < joinSilence {
		previousHost = nil // the join failed
	}
	inherited := uint32(0)
	if previousHost != nil {
		inherited = previousHost.status.label
	}
	base, labelled := startedLabelBase(descriptor.gameA, inherited, status.label, status.searchedLabel)
	// "Reconnect" searches for a started room and opens a waiting one under the
	// same label if there is none.
	reconnectLobby := labelled && status.searched && status.searchedLabel == descriptor.gameA && previousHost == nil
	status.label = base
	status.started = labelled && !reconnectLobby
	status.searched = false
	status.joinedHost = nil
	if !reconnectLobby {
		status.match = nil
	}
	if previousHost != nil && status.started {
		previousHost.status.match = owner
	}

	for _, guest := range s.identities {
		if guest.principal == nil || guest.principal == owner {
			continue
		}
		joined := &guest.principal.status
		if !status.started { // this is a new room
			if joined.joinedHost == owner {
				joined.joinedHost = nil
			}
			if joined.match == owner {
				joined.match = nil
			}
		}
		if previousHost != nil && !s.hasSessionLocked(previousHost) {
			// The host left, so the other guests are in this room now.
			if joined.joinedHost == previousHost {
				joined.joinedHost = owner
			}
			if joined.match == previousHost && status.started {
				joined.match = owner
			}
		}
	}
}

func (s *serverState) hasSessionLocked(host *principal) bool {
	for _, session := range s.sessions {
		if session.owner == host {
			return true
		}
	}
	return false
}
