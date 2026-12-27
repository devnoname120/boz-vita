package main

import (
	"bytes"
	"net"
	"testing"
	"time"
)

const (
	testGuestSource = "198.51.100.24"
	blankJoin       = "C#?0"
)

type announcementFixture struct {
	*crossplayFixture
	t *testing.T
}

func newAnnouncementFixture(t *testing.T, guestSource string) announcementFixture {
	f := newCrossplayFixture(t, testLegacyRoom(), guestSource)
	return announcementFixture{f, t}
}

func (f announcementFixture) stun(ip string, port int) {
	f.state.noteSTUNBinding(&net.UDPAddr{IP: net.ParseIP(ip), Port: port})
}

func (f announcementFixture) wait(duration time.Duration) { f.now = f.now.Add(duration) }

// guestRoom publishes and closes a room of the guest with this public port.
func (f announcementFixture) guestRoom(owner *identity, public string, port int) {
	f.t.Helper()
	ip, _ := ipv4Of(public)
	room := hostAddress{
		private: peerAddress{ip: [4]byte{40, 30, 20, 10}, port: [2]byte{0xC5, 0xC3}},
		public:  peerAddress{ip: reverseIPv4(ip), port: [2]byte{byte(port), byte(port >> 8)}},
	}
	f.state.deleteSession(owner, f.publish(f.t, owner, room.legacyBlob()))
}

func (f announcementFixture) complete(message string) string {
	host, _ := parseHostAddress(testLegacyRoom())
	result, _ := f.state.completeJoinAnnouncementLocked(f.guest, host, []byte(message))
	return string(result)
}

func (f announcementFixture) expect(name, want string) {
	f.t.Helper()
	if got := f.complete(blankJoin); got != want {
		f.t.Errorf("%s: %q, want %q", name, got, want)
	}
}

func TestBlankJoinAnnouncementGetsPublicAddress(t *testing.T) {
	f := newAnnouncementFixture(t, testGuestSource)
	f.expect("nothing known", blankJoin)
	f.stun(testGuestSource, 28194)
	f.stun("203.0.113.77", 1234)
	f.expect("new player", "C198.51.100.24:28194#198.51.100.24:28194?0")
	f.wait(joinSTUNWindow + time.Second)
	f.expect("old binding", blankJoin)
	for _, message := range []string{"C198.51.100.24:1#10.20.30.40:2?0", "D#?0", "C#", "", "C1.2.3.4:5#?0"} {
		f.stun(testGuestSource, 28194)
		if got := f.complete(message); got != message {
			t.Errorf("%q became %q", message, got)
		}
	}
	if got := f.complete("C#?0\x00"); got != "C198.51.100.24:28194#198.51.100.24:28194?0\x00" {
		t.Errorf("suffix: %q", got)
	}
}

func TestBlankJoinAnnouncementUsesPublishedRoom(t *testing.T) {
	f := newAnnouncementFixture(t, testGuestSource)
	f.guestRoom(f.guest, testGuestSource, 28194)
	f.stun(testGuestSource, 28194)
	f.stun(testGuestSource, 28206) // voice socket
	f.expect("voice socket is newer", "C198.51.100.24:28194#10.20.30.40:50117?0")
	f.wait(joinSTUNWindow + time.Second)
	f.stun(testGuestSource, 30000)
	f.expect("NAT mapping changed", "C198.51.100.24:30000#10.20.30.40:50117?0")
	f.guest.setSourceAddress("198.51.100.99")
	f.stun("198.51.100.99", 40000)
	f.expect("changed network", "C198.51.100.99:40000#198.51.100.99:40000?0")
}

func TestBlankJoinAnnouncementOnHostNetworkNeedsPrivateAddress(t *testing.T) {
	f := newAnnouncementFixture(t, testHostSource)
	f.stun(testHostSource, 28194)
	f.expect("unknown private address", blankJoin)
	f.guestRoom(f.guest, testHostSource, 28194)
	f.expect("known private address", "C203.0.113.9:28194#10.20.30.40:50117?0")
}

func TestBlankJoinAnnouncementWithSeveralPlayersOnOneNetwork(t *testing.T) {
	f := newAnnouncementFixture(t, testGuestSource)
	other, _ := f.state.createIdentityForSource(102, testGuestSource)
	markTestLobbiesActive(f.state, other)
	f.stun(testGuestSource, 28194)
	f.expect("only one binding", "C198.51.100.24:28194#198.51.100.24:28194?0")
	f.stun(testGuestSource, 30000)
	f.expect("ambiguous", blankJoin)
	f.guestRoom(other, testGuestSource, 30000)
	f.expect("other port is claimed", "C198.51.100.24:28194#198.51.100.24:28194?0")
	f.guestRoom(f.guest, testGuestSource, 28194)
	f.stun(testGuestSource, 31000)
	f.expect("own port is known", "C198.51.100.24:28194#10.20.30.40:50117?0")
}

func TestSTUNBindingsAreBounded(t *testing.T) {
	f := newAnnouncementFixture(t, testGuestSource)
	for port := 1; port <= 3*maxSTUNBindingsPerIP; port++ {
		f.stun(testGuestSource, port)
	}
	if got := len(f.state.stunBindings[testGuestSource]); got != maxSTUNBindingsPerIP {
		t.Errorf("%d bindings kept", got)
	}
	f.wait(stunBindingTTL + time.Second)
	f.stun("203.0.113.77", 1)
	if got := len(f.state.stunBindings); got != 1 {
		t.Errorf("%d addresses kept", got)
	}
}

func TestSTUNServiceReportsBindings(t *testing.T) {
	udp, err := newUDPControlServer("127.0.0.1", 0)
	if err != nil {
		t.Fatal(err)
	}
	seen := make(chan *net.UDPAddr, 1)
	udp.onBinding = func(address *net.UDPAddr) { seen <- address }
	done := make(chan struct{})
	go func() { _ = udp.serve(); close(done) }()
	defer func() { udp.close(); <-done }()
	client, err := net.DialUDP("udp4", nil, udp.address())
	if err != nil {
		t.Fatal(err)
	}
	defer client.Close()
	if _, err := client.Write(append([]byte{0, 1, 0, 0}, make([]byte, 16)...)); err != nil {
		t.Fatal(err)
	}
	select {
	case address := <-seen:
		if address.Port != client.LocalAddr().(*net.UDPAddr).Port {
			t.Errorf("reported %s", address)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("no binding reported")
	}
}

func TestCompletedJoinAnnouncementIsDelivered(t *testing.T) {
	f := newAnnouncementFixture(t, testGuestSource)
	f.stun(testGuestSource, 28194)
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
	if !f.state.routeGlobalMessage(f.guest, f.host.userID, []byte(blankJoin)) {
		t.Fatal("announcement was not delivered")
	}
	if frame := <-delivered; !bytes.Contains(frame, []byte("C198.51.100.24:28194#198.51.100.24:28194?0")) {
		t.Fatalf("delivered %q", frame)
	}
	if f.guest.principal.addressFormat != addressFormatUnknown {
		t.Error("a blank announcement is not proof of a format")
	}
}
