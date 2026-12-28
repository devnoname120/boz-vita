package main

import "fmt"

// Every game uploads usage statistics once after it logs in, before its first
// search. The original releases send them as event type 2. The Vita port and the
// patched iOS and Android releases send their platform in the upper two bits of
// the type and their online revision in the lower six.
const (
	loginReportEvent    = 2
	clientPlatformShift = 6
	clientRevisionMask  = 1<<clientPlatformShift - 1
	clientMaximumEvent  = 0xff
)

type clientPlatform byte

const (
	clientPlatformUnknown clientPlatform = iota
	clientPlatformVita
	clientPlatformIOS
	clientPlatformAndroid
)

// clientVersion is what a game reports about itself. Nothing proves it, so use
// it only for compatibility.
type clientVersion struct {
	platform clientPlatform
	revision byte
}

func (c clientVersion) String() string {
	name := ""
	switch c.platform {
	case clientPlatformVita:
		name = "vita"
	case clientPlatformIOS:
		name = "ios"
	case clientPlatformAndroid:
		name = "android"
	default:
		return "unknown"
	}
	return fmt.Sprintf("%s/%d", name, c.revision)
}

func clientVersionFromEvent(eventType uint32) clientVersion {
	if eventType > clientMaximumEvent {
		return clientVersion{}
	}
	client := clientVersion{clientPlatform(eventType >> clientPlatformShift), byte(eventType & clientRevisionMask)}
	if client.platform == clientPlatformUnknown || client.revision == 0 {
		return clientVersion{}
	}
	return client
}

// The statistics are a C structure followed by 12-byte entries, one per map and
// mode played. The structure is larger in the 64-bit iOS release.
const (
	loginReportEntrySize  = 12
	loginReportSize       = 196
	loginReportSizeIOS64  = 216
	loginReportMaxEntries = 256
)

// loginReportFormat returns the address format that a player reads, as far as
// its login report tells.
func loginReportFormat(eventType uint32, size int) addressFormat {
	switch clientVersionFromEvent(eventType).platform {
	case clientPlatformIOS:
		return addressFormatIOS
	case clientPlatformVita, clientPlatformAndroid:
		return addressFormatLegacy
	}
	isReport := func(base int) bool {
		return size >= base && size <= base+loginReportMaxEntries*loginReportEntrySize && (size-base)%loginReportEntrySize == 0
	}
	switch {
	case eventType != loginReportEvent:
		return addressFormatUnknown
	case isReport(loginReportSizeIOS64):
		return addressFormatIOS
	case isReport(loginReportSize):
		return addressFormatLegacy
	}
	return addressFormatUnknown
}

// recordLoginReport remembers the version of a player and picks the address
// format until the player publishes a room. The format is only a guess: a 32-bit
// iOS release sends the smaller report, and a failed join on the host's network
// still switches to the other format.
func (s *serverState) recordLoginReport(player *identity, eventType uint32, size int) {
	format := loginReportFormat(eventType, size)
	client := clientVersionFromEvent(eventType)
	if player.principal == nil || (eventType != loginReportEvent && client.platform == clientPlatformUnknown) {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	player.principal.client = client
	serverLog.info("client version user=%016x name=%q client=%s", player.userID, player.name(), client)
	if format == addressFormatUnknown || player.principal.addressFormat != addressFormatUnknown || player.principal.guessedFormat == format {
		return
	}
	player.principal.guessedFormat = format
	serverLog.info("address format guessed user=%016x name=%q format=%s reason=login_report",
		player.userID, player.name(), format)
}

// canLoadMap reports whether a player can join a room of a map. A map vote
// searches for any map, and mods of the Android release host maps that other
// games cannot load. Vita revision 1 joins them anyway; later ones skip them.
func (c clientVersion) canLoadMap(hash uint32) bool {
	if c != (clientVersion{clientPlatformVita, 1}) {
		return true
	}
	switch hash {
	case 0x7c998956, 0xef3be7a8, 0x220c2a65, 0x082c6625, matchmakingVoteRoomHash:
		return true // Kino, Ascension, Call of the Dead, Dead Ops
	}
	return false
}
