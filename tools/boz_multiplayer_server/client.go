package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"fmt"
)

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
	// PortMaster handhelds (github.com/Producdevity/cod-boz-port) run the Android
	// release and report its platform, so this value never appears in an event
	// type. Their revisions are their own.
	clientPlatformPortMaster
)

func (p clientPlatform) String() string {
	switch p {
	case clientPlatformVita:
		return "vita"
	case clientPlatformIOS:
		return "ios"
	case clientPlatformAndroid:
		return "android"
	case clientPlatformPortMaster:
		return "portmaster"
	}
	return "unknown"
}

// clientVersion is what a game reports about itself. Nothing proves it, so use
// it only for compatibility.
type clientVersion struct {
	platform clientPlatform
	revision byte
}

func (c clientVersion) String() string {
	if c.platform == clientPlatformUnknown {
		return c.platform.String()
	}
	return fmt.Sprintf("%s/%d", c.platform, c.revision)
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
	loginReportDeviceID   = 42 // size of the text at the start
	loginReportModel      = 44 // hash of the model name, or -1
	loginReportOSVersion  = 48 // API level or iOS version in the upper half, or -1
)

const (
	loginReportNoValue         = 0xffffffff
	loginReportMinimumAPILevel = 14 // above the last 32-bit iOS version, 10
	loginReportMaximumAPILevel = 199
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

// loginReportPlatform also recognizes the releases that do not report their
// platform. The Vita port has never given the game a model or an OS version,
// and the PortMaster version returns zero for both. These two create a device ID
// of 32 digits; Android has 16. Use the result only for display.
func loginReportPlatform(eventType uint32, event []byte) clientPlatform {
	reported := clientVersionFromEvent(eventType).platform
	if reported != clientPlatformUnknown && reported != clientPlatformAndroid {
		return reported
	}
	switch format := loginReportFormat(eventType, len(event)); {
	case format == addressFormatIOS:
		return clientPlatformIOS
	case format == addressFormatLegacy && len(event) >= loginReportSize:
		model := binary.LittleEndian.Uint32(event[loginReportModel:])
		version := binary.LittleEndian.Uint32(event[loginReportOSVersion:])
		apiLevel := version >> 16
		switch {
		case model == loginReportNoValue && version == loginReportNoValue:
			return clientPlatformVita
		case model == 0 && version == 0 && isGeneratedDeviceID(event[:loginReportDeviceID]):
			return clientPlatformPortMaster
		case version&0xffff == 0 && apiLevel >= loginReportMinimumAPILevel && apiLevel <= loginReportMaximumAPILevel:
			return clientPlatformAndroid
		}
	}
	return reported
}

func isGeneratedDeviceID(field []byte) bool {
	id, _, _ := bytes.Cut(field, []byte{0})
	_, err := hex.DecodeString(string(id))
	return err == nil && len(id) == 32
}

// recordLoginReport remembers the version of a player and picks the address
// format until the player publishes a room. The format is only a guess: a 32-bit
// iOS release sends the smaller report, and a failed join on the host's network
// still switches to the other format.
func (s *serverState) recordLoginReport(player *identity, eventType uint32, event []byte) {
	format := loginReportFormat(eventType, len(event))
	platform := loginReportPlatform(eventType, event)
	client := clientVersionFromEvent(eventType)
	if client.platform != clientPlatformUnknown {
		client.platform = platform
	}
	if player.principal == nil || (eventType != loginReportEvent && client.platform == clientPlatformUnknown) {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	player.principal.client = client
	player.principal.platform = platform
	player.principal.reported = true
	serverLog.info("client version user=%016x name=%q client=%s platform=%s", player.userID, player.name(), client, platform)
	if format == addressFormatUnknown || player.principal.addressFormat != addressFormatUnknown || player.principal.guessedFormat == format {
		return
	}
	player.principal.guessedFormat = format
	serverLog.info("address format guessed user=%016x name=%q format=%s reason=login_report",
		player.userID, player.name(), format)
}

// isOutdated reports whether a player uses a release without the changes for
// online play between Vita, iOS and Android. Those releases report no version.
// Before the login report arrives, the server cannot tell.
func (p *principal) isOutdated() bool {
	return p.reported && p.client.platform == clientPlatformUnknown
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
