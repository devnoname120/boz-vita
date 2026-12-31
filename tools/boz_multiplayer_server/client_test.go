package main

import (
	"encoding/binary"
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

func TestLoginReportPlatform(t *testing.T) {
	report := func(size int, model, osVersion uint32) []byte {
		event := make([]byte, size)
		binary.LittleEndian.PutUint32(event[loginReportModel:], model)
		binary.LittleEndian.PutUint32(event[loginReportOSVersion:], osVersion)
		return event
	}
	withID := func(event []byte, id string) []byte {
		copy(event, id)
		return event
	}
	const none = loginReportNoValue
	const generatedID = "0123456789abcdef0123456789abcdef"
	for _, test := range []struct {
		name  string
		event uint32
		data  []byte
		want  clientPlatform
	}{
		{"Android 16", 2, report(196, 0xd3c10636, 36<<16), clientPlatformAndroid},
		{"Android 5.1 after two matches", 2, report(220, 0xd3c10636, 22<<16), clientPlatformAndroid},
		{"Android without a model", 2, report(196, none, 34<<16), clientPlatformAndroid},
		{"Vita before 02.04", 2, report(208, none, none), clientPlatformVita},
		{"64-bit iOS 27.0.3", 2, report(216, 0x1234, 27<<16|3), clientPlatformIOS},
		{"32-bit iOS 10.0", 2, report(196, 0x1234, 10<<16), clientPlatformUnknown},
		{"32-bit iOS 9.3.5", 2, report(196, 0x1234, 9<<16|3<<8|5), clientPlatformUnknown},
		{"PortMaster", 2, withID(report(208, 0, 0), generatedID), clientPlatformPortMaster},
		{"no values with an Android ID", 2, withID(report(196, 0, 0), generatedID[:16]), clientPlatformUnknown},
		{"no values with another ID", 2, withID(report(196, 0, 0), "x"+generatedID[1:]), clientPlatformUnknown},
		{"no values", 2, report(196, 0, 0), clientPlatformUnknown},
		{"model only", 2, report(196, 0x1234, none), clientPlatformUnknown},
		{"version only", 2, report(196, 0x1234, 250<<16), clientPlatformUnknown},
		{"too short", 2, make([]byte, 40), clientPlatformUnknown},
		{"empty", 2, nil, clientPlatformUnknown},
		{"another event", 5, report(196, none, none), clientPlatformUnknown},
		{"patched iOS", 0x81, report(196, none, none), clientPlatformIOS},
		{"patched Android", 0xc1, report(196, 0xd3c10636, 36<<16), clientPlatformAndroid},
		{"patched Android without a report", 0xc1, nil, clientPlatformAndroid},
		{"patched PortMaster", 0xc1, withID(report(196, 0, 0), generatedID), clientPlatformPortMaster},
		{"patched Vita", 0x42, report(196, 0x1234, 36<<16), clientPlatformVita},
	} {
		if got := loginReportPlatform(test.event, test.data); got != test.want {
			t.Errorf("%s: %s, want %s", test.name, got, test.want)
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
			f.state.recordLoginReport(f.guest, report.event, make([]byte, report.size))
			if blob := f.search(); iosView(blob) != want {
				t.Errorf("%s room, iOS report %v: %v", name, report, iosView(blob))
			}
			if blob := f.search(); legacyView(blob) != want {
				t.Errorf("%s room, iOS report %v: no retry in the other format", name, report)
			}
		}
		for _, event := range []uint32{2, 0x41, 0xc1} {
			f := newCrossplayFixture(t, room, testHostSource)
			f.state.recordLoginReport(f.guest, event, make([]byte, 196))
			if blob := f.search(); legacyView(blob) != want || vitaView(blob) != want {
				t.Errorf("%s room, legacy report %#x: %v", name, event, legacyView(blob))
			}
		}
	}
}

func TestPublishedRoomOutranksLoginReport(t *testing.T) {
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.publish(t, f.guest, testIOSRoom())
	f.state.recordLoginReport(f.guest, 0x41, make([]byte, 196))
	if f.guest.principal.addressFormat != addressFormatIOS || f.guest.principal.guessedFormat != addressFormatUnknown {
		t.Error("a login report replaced what the player's room showed")
	}
	if f.guest.principal.client.String() != "vita/1" {
		t.Error("the version was not stored")
	}
}

func TestClientVersionFollowsTheLastLogin(t *testing.T) {
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.state.recordLoginReport(f.guest, 0x41, make([]byte, 196))
	f.state.recordLoginReport(f.guest, 5, make([]byte, 196)) // another event
	if got := f.guest.principal.client.String(); got != "vita/1" {
		t.Errorf("an unrelated event changed the version to %s", got)
	}
	f.state.recordLoginReport(f.guest, 2, make([]byte, 196))
	if got := f.guest.principal.client.String(); got != "unknown" {
		t.Errorf("an older game kept the version %s", got)
	}
}

func TestPatchedPortMasterIsNotOutdated(t *testing.T) {
	report := make([]byte, loginReportSize)
	copy(report, "0123456789abcdef0123456789abcdef")
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.state.recordLoginReport(f.guest, loginReportEvent, report)
	if player := f.guest.principal; player.client.String() != "unknown" || !player.isOutdated() {
		t.Errorf("unpatched: client=%s outdated=%t", player.client, player.isOutdated())
	}
	f.state.recordLoginReport(f.guest, 0xc1, report)
	if player := f.guest.principal; player.client.String() != "portmaster/1" || player.isOutdated() || player.guessedFormat != addressFormatLegacy {
		t.Errorf("patched: client=%s outdated=%t format=%s", player.client, player.isOutdated(), player.guessedFormat)
	}
}

func TestClientVersionIsLogged(t *testing.T) {
	output := captureServerLog(t)
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.state.recordLoginReport(f.guest, 0x81, make([]byte, 216))
	if !strings.Contains(output.String(), "client=ios/1") {
		t.Errorf("log: %s", output)
	}
}

func TestFirstVitaRevisionIsNotOfferedOtherMaps(t *testing.T) {
	const nacht, modded = 0x0ffc6b53, 0xacf1d971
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
		f.state.recordLoginReport(f.guest, test.event, make([]byte, 196))
		for _, session := range f.state.sessions {
			session.descriptor.gameA, session.descriptor.gameD = test.roomMap, test.roomMap
		}
		f.criteria.mapHash = test.searched
		if got := f.search() != nil; got != test.want {
			t.Errorf("event %#x, room %08x, search %08x: offered %t, want %t", test.event, test.roomMap, test.searched, got, test.want)
		}
	}
}
