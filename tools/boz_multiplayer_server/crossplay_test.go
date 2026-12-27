package main

import (
	"bytes"
	"net"
	"testing"
	"time"
)

var (
	testPrivateAddress = peerAddress{ip: [4]byte{37, 1, 168, 192}, port: [2]byte{0xC6, 0xC3}} // 192.168.1.37
	testPublicAddress  = peerAddress{ip: [4]byte{9, 113, 0, 203}, port: [2]byte{0x12, 0xA1}}  // 203.0.113.9
)

const (
	testHostSource  = "203.0.113.9"
	testOtherSource = "198.51.100.7"
)

func testHostAddress() hostAddress {
	return hostAddress{
		private: testPrivateAddress, privateIsKnown: true, public: testPublicAddress, natType: 2,
	}
}

// Real clients fill the unused address records with other local addresses.
func testLegacyRoom() []byte {
	blob := testHostAddress().legacyBlob()
	copy(blob[6:12], []byte{1, 2, 3, 4, 5, 6})
	return blob
}

func testIOSRoom() []byte {
	blob := testHostAddress().iosBlob()
	writeIOSAddress(blob, 0x13, peerAddress{ip: [4]byte{1, 2, 3, 4}})
	return blob
}

func testVitaRoom(primary addressFormat) []byte { return testHostAddress().combinedBlob(primary) }

// The offsets that each release reads, whatever the size of the blob.
func legacyView(blob []byte) [2]peerAddress {
	return [2]peerAddress{readLegacyAddress(blob, 0), readLegacyAddress(blob, legacyPublicAddressOffset)}
}

func iosView(blob []byte) [2]peerAddress {
	private, _ := readIOSAddress(blob, 0)
	public, _ := readIOSAddress(blob, iosPublicAddressOffset)
	return [2]peerAddress{private, public}
}

func vitaView(blob []byte) [2]peerAddress {
	if len(blob) != iosAddressSize {
		return legacyView(blob)
	}
	view := iosView(blob)
	if string(blob[vitaMarkerOffset:vitaMarkerOffset+4]) == vitaMarker {
		view[0] = readLegacyAddress(blob, vitaPrivateAddressOffset)
	}
	return view
}

func TestRoomAddressIsReadableByKnownGuests(t *testing.T) {
	want := [2]peerAddress{testPrivateAddress, testPublicAddress}
	rooms := map[string][]byte{
		"legacy": testLegacyRoom(), "ios": testIOSRoom(),
		"vita": testVitaRoom(addressFormatIOS), "vita legacy": testVitaRoom(addressFormatLegacy),
	}
	for name, room := range rooms {
		original := append([]byte(nil), room...)
		if got := legacyView(hostAddressForGuest(room, addressFormatLegacy, 0)); got != want {
			t.Errorf("%s room for a legacy guest: %v", name, got)
		}
		if got := iosView(hostAddressForGuest(room, addressFormatIOS, 0)); got != want {
			t.Errorf("%s room for an iOS guest: %v", name, got)
		}
		if got := vitaView(hostAddressForGuest(room, addressFormatAny, 0)); got != want {
			t.Errorf("%s room for a Vita guest: %v", name, got)
		}
		for _, guess := range []addressFormat{addressFormatUnknown, addressFormatLegacy, addressFormatIOS} {
			blob := hostAddressForGuest(room, addressFormatUnknown, guess)
			if legacyView(blob)[1] != testPublicAddress || iosView(blob)[1] != testPublicAddress {
				t.Errorf("%s room, unknown guest, guess %s: public address missing", name, guess)
			}
			if vitaView(blob) != want {
				t.Errorf("%s room, unknown guest, guess %s: Vita view %v", name, guess, vitaView(blob))
			}
			if guess == addressFormatLegacy && legacyView(blob) != want || guess == addressFormatIOS && iosView(blob) != want {
				t.Errorf("%s room does not follow guess %s", name, guess)
			}
		}
		if !bytes.Equal(room, original) {
			t.Errorf("%s room was modified", name)
		}
	}
}

func TestCompatibleRoomAddressIsUnchanged(t *testing.T) {
	for name, test := range map[string]struct {
		room  []byte
		guest addressFormat
	}{
		"ios to ios":         {testIOSRoom(), addressFormatIOS},
		"ios to vita":        {testIOSRoom(), addressFormatAny},
		"vita to ios":        {testVitaRoom(addressFormatIOS), addressFormatIOS},
		"vita to vita":       {testVitaRoom(addressFormatIOS), addressFormatAny},
		"vita to unknown":    {testVitaRoom(addressFormatIOS), addressFormatUnknown},
		"legacy to legacy":   {testLegacyRoom(), addressFormatLegacy},
		"legacy to vita":     {testLegacyRoom(), addressFormatAny},
		"other size":         {[]byte{1, 2, 3}, addressFormatIOS},
		"other size unknown": {nil, addressFormatUnknown},
	} {
		if got := hostAddressForGuest(test.room, test.guest, 0); !bytes.Equal(got, test.room) {
			t.Errorf("%s: %x", name, got)
		}
	}
}

func TestUnknownGuestKeepsHostPrivateAddressFormat(t *testing.T) {
	want := [2]peerAddress{testPrivateAddress, testPublicAddress}
	if got := iosView(hostAddressForGuest(testIOSRoom(), addressFormatUnknown, 0)); got != want {
		t.Errorf("iOS room: %v", got)
	}
	if got := legacyView(hostAddressForGuest(testLegacyRoom(), addressFormatUnknown, 0)); got != want {
		t.Errorf("legacy room: %v", got)
	}
}

func TestIOSRoomWithIPv6Addresses(t *testing.T) {
	room := testIOSRoom()
	room[0] = 0
	blob := hostAddressForGuest(room, addressFormatUnknown, 0)
	if !bytes.Equal(blob[:19], room[:19]) || legacyView(blob)[1] != testPublicAddress {
		t.Errorf("IPv6 private address: %x", blob)
	}
	room[iosPublicAddressOffset] = 0
	if got := hostAddressForGuest(room, addressFormatLegacy, 0); !bytes.Equal(got, room) {
		t.Errorf("IPv6 public address: %x", got)
	}
}

type crossplayFixture struct {
	state       *serverState
	host, guest *identity
	now         time.Time
	criteria    matchmakingFindCriteria
}

func newCrossplayFixture(t *testing.T, room []byte, guestSource string) *crossplayFixture {
	t.Helper()
	f := &crossplayFixture{state: newServerState(0, nil), now: time.Date(2026, 12, 27, 12, 0, 0, 0, time.UTC)}
	f.state.now = func() time.Time { return f.now }
	f.host, _ = f.state.createIdentityForSource(100, testHostSource)
	f.guest, _ = f.state.createIdentityForSource(101, guestSource)
	markTestLobbiesActive(f.state, f.host, f.guest)
	f.criteria = matchmakingFindCriteria{limit: 50, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true}
	f.publish(t, f.host, room)
	return f
}

func (f *crossplayFixture) publish(t *testing.T, owner *identity, room []byte) []byte {
	t.Helper()
	sessionID, err := f.state.createSession(owner, matchmakingDescriptor{
		commonAddress: room, baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 17, playerID: owner.userID,
	})
	if err != nil {
		t.Fatal(err)
	}
	return sessionID
}

func (f *crossplayFixture) search() []byte {
	f.now = f.now.Add(2 * time.Second)
	if sessions := f.state.findSessionsFor(f.guest, f.criteria); len(sessions) != 0 {
		return sessions[0].descriptor.commonAddress
	}
	return nil
}

func TestPublishedRoomTeachesAddressFormat(t *testing.T) {
	for name, test := range map[string]struct {
		room []byte
		want addressFormat
	}{
		"ios": {testIOSRoom(), addressFormatIOS}, "legacy": {testLegacyRoom(), addressFormatLegacy},
		"vita": {testVitaRoom(addressFormatIOS), addressFormatAny}, "vita legacy": {testVitaRoom(addressFormatLegacy), addressFormatAny},
		"other": {[]byte{1}, addressFormatUnknown},
	} {
		f := newCrossplayFixture(t, testIOSRoom(), testOtherSource)
		sessionID := f.publish(t, f.guest, test.room)
		if got := f.guest.principal.addressFormat; got != test.want {
			t.Errorf("%s: learned %s", name, got)
		}
		f.state.deleteSession(f.guest, sessionID)
		if test.want == addressFormatLegacy && legacyView(f.search()) != [2]peerAddress{testPrivateAddress, testPublicAddress} {
			t.Errorf("%s: room was not translated", name)
		}
	}
	f := newCrossplayFixture(t, testIOSRoom(), testOtherSource)
	if stored := f.state.findSessions()[0].descriptor.commonAddress; !bytes.Equal(stored, testIOSRoom()) {
		t.Errorf("stored room was translated: %x", stored)
	}
	if own := f.state.findSessionsFor(f.host, matchmakingFindCriteria{}); len(own) != 1 || !bytes.Equal(own[0].descriptor.commonAddress, testIOSRoom()) {
		t.Error("host's own room was translated")
	}
}

func TestFailedJoinOnSameNetworkRetriesOtherFormatOnce(t *testing.T) {
	want := [2]peerAddress{testPrivateAddress, testPublicAddress}
	for name, test := range map[string]struct {
		room          []byte
		first, second func([]byte) [2]peerAddress
	}{
		"ios host": {testIOSRoom(), iosView, legacyView}, "legacy host": {testLegacyRoom(), legacyView, iosView},
		"vita host": {testVitaRoom(addressFormatIOS), iosView, legacyView},
	} {
		f := newCrossplayFixture(t, test.room, testHostSource)
		blob := f.search()
		if blob == nil || test.first(blob) != want {
			t.Fatalf("%s: first offer %x", name, blob)
		}
		// The join announcement and the offer both report the failure.
		f.state.recordJoinAttempt(f.state.sessionOrder[0], f.guest)
		blob = f.search()
		if blob == nil || test.second(blob) != want {
			t.Fatalf("%s: second offer %x", name, blob)
		}
		if f.search() != nil {
			t.Fatalf("%s: no cooldown after both formats failed", name)
		}
		f.now = f.now.Add(failedJoinCooldown)
		if blob = f.search(); blob == nil || test.second(blob) != want {
			t.Fatalf("%s: offer after cooldown %x", name, blob)
		}
	}
}

func TestFailedJoinKeepsCooldownWhenFormatIsNotTheCause(t *testing.T) {
	f := newCrossplayFixture(t, testIOSRoom(), testOtherSource)
	if f.search() == nil || f.search() != nil {
		t.Error("guest on another network skipped the cooldown")
	}
	f = newCrossplayFixture(t, testIOSRoom(), testHostSource)
	f.guest.principal.addressFormat = addressFormatIOS
	if f.search() == nil || f.search() != nil {
		t.Error("known guest skipped the cooldown")
	}
}

func TestReversedJoinAnnouncementIsCorrected(t *testing.T) {
	const source = "198.51.100.24"
	for name, test := range map[string]struct{ message, want string }{
		"reversed":          {"C24.100.51.198:50117#40.30.20.10:50117?0\x00", "C198.51.100.24:50117#10.20.30.40:50117?0\x00"},
		"reversed loopback": {"C24.100.51.198:50117#1.0.0.127:50117?0", "C198.51.100.24:50117#1.0.0.127:50117?0"},
		"correct":           {"C198.51.100.24:50117#10.20.30.40:50117?0", ""},
		"other address":     {"C1.2.3.4:50117#10.20.30.40:50117?0", ""},
		"IPv6":              {"C2001:db8::1:50117#fe80::1:50117?0", ""},
		"other kind":        {"D24.100.51.198:50117#40.30.20.10:50117?0", ""},
		"out of range":      {"C24.100.51.198:50117#999.30.20.10:50117?0", ""},
	} {
		got, changed := correctJoinAnnouncement([]byte(test.message), source)
		if test.want == "" {
			test.want = test.message
		}
		if string(got) != test.want || changed != (test.want != test.message) {
			t.Errorf("%s: %q changed=%t", name, got, changed)
		}
	}
	if _, changed := correctJoinAnnouncement([]byte("C24.100.51.198:1#40.30.20.10:1?0"), ""); changed {
		t.Error("corrected without a source address")
	}
}

func TestCorrectedJoinAnnouncementIsDelivered(t *testing.T) {
	f := newCrossplayFixture(t, testLegacyRoom(), "198.51.100.24")
	serverSide, clientSide := net.Pipe()
	defer serverSide.Close()
	defer clientSide.Close()
	delete(f.state.lobbyConnections, f.host.userID)
	f.state.registerLobby(f.host, &lobbyConnection{conn: serverSide, address: serverSide.RemoteAddr()})
	delivered := make(chan []byte, 1)
	go func() {
		frame, _ := readTestFrame(clientSide)
		delivered <- frame
	}()
	if !f.state.routeGlobalMessage(f.guest, f.host.userID, []byte("C24.100.51.198:50117#40.30.20.10:50117?0")) {
		t.Fatal("announcement was not delivered")
	}
	if frame := <-delivered; !bytes.Contains(frame, []byte("C198.51.100.24:50117#10.20.30.40:50117?0")) {
		t.Fatalf("delivered %q", frame)
	}
	if got := f.guest.principal.addressFormat; got != addressFormatIOS {
		t.Errorf("learned %s", got)
	}
}

func TestLoginReportFormat(t *testing.T) {
	for _, test := range []struct {
		event uint32
		size  int
		want  addressFormat
	}{
		// Sizes sent by real clients.
		{2, 228, addressFormatIOS}, {2, 240, addressFormatIOS},
		{2, 196, addressFormatLegacy}, {2, 208, addressFormatLegacy}, {2, 220, addressFormatLegacy},
		{2, 232, addressFormatLegacy}, {2, 388, addressFormatLegacy},
		{2, 0, addressFormatUnknown}, {2, 184, addressFormatUnknown}, {2, 216, addressFormatUnknown},
		{2, 229, addressFormatUnknown}, {2, 1 << 20, addressFormatUnknown}, {1, 228, addressFormatUnknown},
	} {
		if got := loginReportFormat(test.event, test.size); got != test.want {
			t.Errorf("event %d, %d bytes: %s, want %s", test.event, test.size, got, test.want)
		}
	}
}

func TestLoginReportSelectsPrivateAddressForFirstJoin(t *testing.T) {
	want := [2]peerAddress{testPrivateAddress, testPublicAddress}
	for name, room := range map[string][]byte{
		"ios": testIOSRoom(), "legacy": testLegacyRoom(), "vita": testVitaRoom(addressFormatIOS), "vita legacy": testVitaRoom(addressFormatLegacy),
	} {
		f := newCrossplayFixture(t, room, testHostSource)
		f.state.guessAddressFormat(f.guest, 2, 240)
		if blob := f.search(); iosView(blob) != want {
			t.Errorf("%s room, iOS report: %v", name, iosView(blob))
		}
		if blob := f.search(); legacyView(blob) != want {
			t.Errorf("%s room, iOS report: no retry in the other format", name)
		}
		f = newCrossplayFixture(t, room, testHostSource)
		f.state.guessAddressFormat(f.guest, 2, 196)
		if blob := f.search(); legacyView(blob) != want || vitaView(blob) != want {
			t.Errorf("%s room, legacy report: %v", name, legacyView(blob))
		}
	}
}

func TestPublishedRoomOutranksLoginReport(t *testing.T) {
	f := newCrossplayFixture(t, testLegacyRoom(), testHostSource)
	f.publish(t, f.guest, testIOSRoom())
	f.state.guessAddressFormat(f.guest, 2, 196)
	if f.guest.principal.addressFormat != addressFormatIOS || f.guest.principal.guessedFormat != addressFormatUnknown {
		t.Error("a login report replaced what the player's room showed")
	}
}
