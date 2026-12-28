package main

import (
	"strings"
	"testing"
)

func TestClientVersionFromEvent(t *testing.T) {
	for event, want := range map[uint32]string{
		0x41: "vita/1", 0x81: "ios/1", 0xc1: "android/1", 0xbf: "ios/63",
		0: "unknown", 2: "unknown", 0x3f: "unknown", 0x40: "unknown", 0x80: "unknown", 0x141: "unknown", 0xffffff81: "unknown",
	} {
		if got := clientVersionFromEvent(event).String(); got != want {
			t.Errorf("event %#x: %s, want %s", event, got, want)
		}
	}
}

func TestLoginReportFormat(t *testing.T) {
	for _, test := range []struct {
		event uint32
		size  int
		want  addressFormat
	}{
		// Sizes sent by real clients. 216 is iOS before its first match.
		{2, 216, addressFormatIOS}, {2, 228, addressFormatIOS}, {2, 240, addressFormatIOS}, {2, 252, addressFormatIOS},
		{2, 196, addressFormatLegacy}, {2, 208, addressFormatLegacy}, {2, 220, addressFormatLegacy},
		{2, 232, addressFormatLegacy}, {2, 388, addressFormatLegacy},
		{2, 0, addressFormatUnknown}, {2, 184, addressFormatUnknown}, {2, 204, addressFormatUnknown},
		{2, 229, addressFormatUnknown}, {2, 1 << 20, addressFormatUnknown}, {1, 228, addressFormatUnknown},
		// A reported platform outranks the size, which a 32-bit iOS release shares with Android.
		{0x81, 196, addressFormatIOS}, {0x41, 388, addressFormatLegacy}, {0xc1, 196, addressFormatLegacy},
		{0x141, 228, addressFormatUnknown},
	} {
		if got := loginReportFormat(test.event, test.size); got != test.want {
			t.Errorf("event %#x, %d bytes: %s, want %s", test.event, test.size, got, test.want)
		}
	}
}

func TestLoginReportSelectsPrivateAddressForFirstJoin(t *testing.T) {
	want := [2]peerAddress{testPrivateAddress, testPublicAddress}
	for name, room := range map[string][]byte{
		"ios": testIOSRoom(), "legacy": testLegacyRoom(), "vita": testVitaRoom(addressFormatIOS), "vita legacy": testVitaRoom(addressFormatLegacy),
	} {
		for _, report := range []struct {
			event uint32
			size  int
		}{{2, 216}, {2, 240}, {0x81, 240}, {0x81, 196}} {
			f := newCrossplayFixture(t, room, testHostSource)
			f.state.recordLoginReport(f.guest, report.event, report.size)
			if blob := f.search(); iosView(blob) != want {
				t.Errorf("%s room, iOS report %v: %v", name, report, iosView(blob))
			}
			if blob := f.search(); legacyView(blob) != want {
				t.Errorf("%s room, iOS report %v: no retry in the other format", name, report)
			}
		}
		for _, event := range []uint32{2, 0x41, 0xc1} {
			f := newCrossplayFixture(t, room, testHostSource)
			f.state.recordLoginReport(f.guest, event, 196)
			if blob := f.search(); legacyView(blob) != want || vitaView(blob) != want {
				t.Errorf("%s room, legacy report %#x: %v", name, event, legacyView(blob))
			}
		}
	}
}

func TestPublishedRoomOutranksLoginReport(t *testing.T) {
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.publish(t, f.guest, testIOSRoom())
	f.state.recordLoginReport(f.guest, 0x41, 196)
	if f.guest.principal.addressFormat != addressFormatIOS || f.guest.principal.guessedFormat != addressFormatUnknown {
		t.Error("a login report replaced what the player's room showed")
	}
	if f.guest.principal.client.String() != "vita/1" {
		t.Error("the version was not stored")
	}
}

func TestClientVersionFollowsTheLastLogin(t *testing.T) {
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.state.recordLoginReport(f.guest, 0x41, 196)
	f.state.recordLoginReport(f.guest, 5, 196) // another event
	if got := f.guest.principal.client.String(); got != "vita/1" {
		t.Errorf("an unrelated event changed the version to %s", got)
	}
	f.state.recordLoginReport(f.guest, 2, 196)
	if got := f.guest.principal.client.String(); got != "unknown" {
		t.Errorf("an older game kept the version %s", got)
	}
}

func TestClientVersionIsLogged(t *testing.T) {
	output := captureServerLog(t)
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.state.recordLoginReport(f.guest, 0x81, 216)
	if !strings.Contains(output.String(), "client=ios/1") {
		t.Errorf("log: %s", output)
	}
}

func TestFirstVitaRevisionIsNotOfferedOtherMaps(t *testing.T) {
	const nacht, modded = 0x0ffc6b53, 0x1b13d6c8
	for _, test := range []struct {
		event    uint32 // of the login report
		roomMap  uint32
		searched uint32
		want     bool
	}{
		{0x41, modded, matchmakingAnyMapHash, false}, {0x41, nacht, matchmakingAnyMapHash, false},
		{0x41, 0x7c998956, matchmakingAnyMapHash, true}, {0x41, 0xef3be7a8, matchmakingAnyMapHash, true},
		{0x41, 0x220c2a65, matchmakingAnyMapHash, true}, {0x41, 0x082c6625, matchmakingAnyMapHash, true},
		{0x41, matchmakingVoteRoomHash, matchmakingAnyMapHash, true}, {0x41, 0x7c998956, 0x7c998956, true},
		// Later Vita revisions choose themselves, and others may have the maps.
		{0x42, modded, matchmakingAnyMapHash, true}, {0x81, modded, matchmakingAnyMapHash, true},
		{2, modded, matchmakingAnyMapHash, true}, {2, modded, modded, true},
	} {
		f := newCrossplayFixture(t, testLegacyRoom(), testOtherSource)
		f.state.recordLoginReport(f.guest, test.event, 196)
		for _, session := range f.state.sessions {
			session.descriptor.gameA, session.descriptor.gameD = test.roomMap, test.roomMap
		}
		f.criteria.mapHash = test.searched
		if got := f.search() != nil; got != test.want {
			t.Errorf("event %#x, room %08x, search %08x: offered %t, want %t", test.event, test.roomMap, test.searched, got, test.want)
		}
	}
}
