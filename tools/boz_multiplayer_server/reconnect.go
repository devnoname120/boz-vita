package main

// "Reconnect" searches for the label of a started match, first to check whether
// there is one and then to join it. See "Reconnecting" in
// docs/multiplayer-protocol.md.

func (s *serverState) isReconnectLocked(requester *principal, criteria matchmakingFindCriteria) bool {
	if !criteria.hasMapHash {
		return false
	}
	if _, started := startedLabelBase(criteria.mapHash, requester.status.label); started {
		return true
	}
	// The maps of mods are only known from their rooms.
	for _, session := range s.sessions {
		if session.owner != nil && isStartedLabel(criteria.mapHash, session.owner.status.label) {
			return true
		}
	}
	return false
}

// canReconnectTo compares the labels like the original service, but also finds
// the player's own match under another label: guests of a map vote search for
// "s_", whatever the label of their host's room is.
func (p *principal) canReconnectTo(session *publishedSession, label uint32) bool {
	return session.label == label || session.owner == p.status.match && session.owner.status.started
}

// reconnectLabel returns the label for a search result. The game does not read
// it, but the Vita port skips rooms with maps that it does not have, and before
// revision 3 it does not know the labels of started matches.
func (p *publishedSession) reconnectLabel(client clientVersion) uint32 {
	if client.platform != clientPlatformVita || client.revision >= 3 {
		return p.label
	}
	switch label := p.owner.status.label; label {
	case 0, matchmakingAnyMapHash:
		return matchmakingVoteRoomHash
	default:
		return label
	}
}
