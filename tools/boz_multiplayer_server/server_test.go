package main

import (
	"bytes"
	"encoding/binary"
	"io"
	"net"
	"strings"
	"sync"
	"testing"
	"time"
)

type testEnvironment struct {
	state *serverState
	tcp   *tcpServer
	udp   *udpControlServer
	wg    sync.WaitGroup
}

func newTestEnvironment(t *testing.T) *testEnvironment {
	t.Helper()
	udp, err := newUDPControlServer("127.0.0.1", 0)
	if err != nil {
		t.Fatal(err)
	}
	state := newServerState(0, nil)
	tcp, err := newTCPServer("127.0.0.1", 0, state)
	if err != nil {
		udp.close()
		t.Fatal(err)
	}
	environment := &testEnvironment{state: state, tcp: tcp, udp: udp}
	environment.wg.Add(2)
	go func() {
		defer environment.wg.Done()
		if err := tcp.serve(); err != nil {
			t.Errorf("TCP server: %v", err)
		}
	}()
	go func() {
		defer environment.wg.Done()
		if err := udp.serve(); err != nil {
			t.Errorf("UDP server: %v", err)
		}
	}()
	return environment
}

func (e *testEnvironment) close() {
	e.udp.close()
	e.tcp.close()
	e.wg.Wait()
}

func markTestLobbiesActive(state *serverState, values ...*identity) {
	state.mu.Lock()
	defer state.mu.Unlock()
	for _, value := range values {
		state.lobbyConnections[value.userID] = &lobbyRegistration{identity: value}
	}
}

func readTestFrame(connection net.Conn) ([]byte, error) {
	header := make([]byte, 4)
	if _, err := io.ReadFull(connection, header); err != nil {
		return nil, err
	}
	size := binary.LittleEndian.Uint32(header)
	body := make([]byte, size)
	_, err := io.ReadFull(connection, body)
	return body, err
}

type parsedTaskReply struct {
	transactionID uint64
	status        uint32
	accepted      byte
	count         uint32
	total         uint32
	reader        *byteReader
}

func readTestTaskReply(connection net.Conn) (parsedTaskReply, error) {
	frame, err := readTestFrame(connection)
	if err != nil {
		return parsedTaskReply{}, err
	}
	if len(frame) < 2 || !bytes.Equal(frame[:2], []byte{0, 1}) {
		return parsedTaskReply{}, protocolError("unexpected task frame %x", frame)
	}
	r := newByteReader(frame[2:])
	transactionID, err := r.uint64()
	if err != nil {
		return parsedTaskReply{}, err
	}
	status, err := r.uint32()
	if err != nil {
		return parsedTaskReply{}, err
	}
	accepted, err := r.uint8()
	if err != nil {
		return parsedTaskReply{}, err
	}
	count, err := r.uint32()
	if err != nil {
		return parsedTaskReply{}, err
	}
	var total uint32
	if count != 0 {
		total, err = r.uint32()
		if err != nil {
			return parsedTaskReply{}, err
		}
	}
	return parsedTaskReply{transactionID, status, accepted, count, total, r}, nil
}

func authenticateTestClient(t *testing.T, environment *testEnvironment, requestedUserID uint64) ([]byte, uint64) {
	t.Helper()
	connection, err := net.DialTimeout("tcp4", environment.tcp.address().String(), 2*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer connection.Close()
	request := testLoginRequest(requestedUserID, 0x11223344, titleID)
	if err := writeAll(connection, append(make([]byte, 4), plainFrame(request)...)); err != nil {
		t.Fatal(err)
	}
	response, err := readTestFrame(connection)
	if err != nil {
		t.Fatal(err)
	}
	if len(response) < 2 || !bytes.Equal(response[:2], []byte{0, 17}) {
		t.Fatalf("auth response=%x", response)
	}
	r := newBitReader(response[2:])
	checks := []struct {
		count int
		want  uint64
	}{{1, 1}, {5, typeUint32}, {32, authStatusOK}, {5, typeUint32}, {32, 0}}
	for _, check := range checks {
		got, err := r.bits(check.count)
		if err != nil || got != check.want {
			t.Fatalf("auth field got=%d want=%d err=%v", got, check.want, err)
		}
	}
	ticket := make([]byte, 128)
	for index := range ticket {
		value, err := r.bits(8)
		if err != nil {
			t.Fatal(err)
		}
		ticket[index] = byte(value)
	}
	if binary.LittleEndian.Uint32(ticket[:4]) != authTicketMagic || binary.LittleEndian.Uint32(ticket[5:9]) != titleID {
		t.Fatalf("invalid ticket header: %x", ticket[:17])
	}
	userID := binary.LittleEndian.Uint64(ticket[25:33])
	if requestedUserID != 0 && userID != requestedUserID {
		t.Fatalf("ticket user=%x want=%x", userID, requestedUserID)
	}
	return append([]byte(nil), ticket[97:121]...), userID
}

func openLobbyClient(t *testing.T, environment *testEnvironment, sessionKey []byte) net.Conn {
	t.Helper()
	connection, err := net.DialTimeout("tcp4", environment.tcp.address().String(), 2*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	if err := connection.SetDeadline(time.Now().Add(2 * time.Second)); err != nil {
		connection.Close()
		t.Fatal(err)
	}
	_ = sessionKey
	return connection
}

func assertTaskShape(t *testing.T, reply parsedTaskReply, status uint32, accepted byte, count, total uint32) {
	t.Helper()
	if reply.status != status || reply.accepted != accepted || reply.count != count || reply.total != total {
		t.Fatalf("task reply status=%d accepted=%d count=%d total=%d", reply.status, reply.accepted, reply.count, reply.total)
	}
}

func TestCreateAccountAuth(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	connection, err := net.DialTimeout("tcp4", environment.tcp.address().String(), 2*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer connection.Close()
	if err := writeAll(connection, append(make([]byte, 4), plainFrame(testCreateAccountRequest(0))...)); err != nil {
		t.Fatal(err)
	}
	response, err := readTestFrame(connection)
	if err != nil {
		t.Fatal(err)
	}
	r := newBitReader(response[2:])
	for _, count := range []int{1, 5, 32, 5, 32} {
		if _, err := r.bits(count); err != nil {
			t.Fatal(err)
		}
	}
	ticket := make([]byte, 128)
	for index := range ticket {
		value, err := r.bits(8)
		if err != nil {
			t.Fatal(err)
		}
		ticket[index] = byte(value)
	}
	username := strings.TrimRight(string(ticket[33:97]), "\x00")
	userID := binary.LittleEndian.Uint64(ticket[25:33])
	want := binary.LittleEndian.Uint64(tiger192([]byte(strings.ToLower(username)))[:8])
	if userID == 0 || userID != want {
		t.Fatalf("generated user=%x want=%x username=%q", userID, want, username)
	}
}

func TestLobbyConnectionIDPrecedesEncryptedTask(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	sessionKey, _ := authenticateTestClient(t, environment, 0x1020304050607080)
	request := (&byteWriter{}).raw([]byte{titleUtilitiesService}).uint8(titleUtilitiesGetServerTime).bytes()
	wire := append(lobbyConnectPreamble(lobbyMessageLimit), plainFrame(testLobbyLogin(nil, 0, 0))...)
	connection := openLobbyClient(t, environment, sessionKey)
	defer connection.Close()
	boundaries := []int{1, 3, 7, 11, 23, 47, len(wire)}
	offset := 0
	for _, boundary := range boundaries {
		end := boundary
		if end > len(wire) {
			end = len(wire)
		}
		if end > offset {
			if err := writeAll(connection, wire[offset:end]); err != nil {
				t.Fatal(err)
			}
			offset = end
		}
	}
	connectionFrame, err := readTestFrame(connection)
	if err != nil || len(connectionFrame) < 2 || !bytes.Equal(connectionFrame[:2], []byte{0, 4}) {
		t.Fatalf("connection frame=%x err=%v", connectionFrame, err)
	}
	connectionID, err := newByteReader(connectionFrame[2:]).uint64()
	if err != nil || connectionID == 0 {
		t.Fatalf("connection ID=%d err=%v", connectionID, err)
	}
	encrypted, err := encryptLobbyRequest(request, sessionKey, 0)
	if err != nil {
		t.Fatal(err)
	}
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	reply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, reply, 0, 1, 1, 1)
}

func TestLobbyLoginTicketRestoresMissingAuthSession(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	sessionKey, userID := authenticateTestClient(t, environment, 0x1020304050607082)
	ticket, err := buildAuthTicket(sessionKey, userID, "RestoredPlayer", unixTime32(), unixTime32()+86400)
	if err != nil {
		t.Fatal(err)
	}
	environment.state.mu.Lock()
	environment.state.identities = nil
	environment.state.mu.Unlock()

	connection := openLobbyClient(t, environment, sessionKey)
	defer connection.Close()
	login := append(lobbyConnectPreamble(lobbyMessageLimit), plainFrame(testLobbyLogin(ticket, 0, 0))...)
	if err := writeAll(connection, login); err != nil {
		t.Fatal(err)
	}
	connectionFrame, err := readTestFrame(connection)
	if err != nil || len(connectionFrame) < 2 || !bytes.Equal(connectionFrame[:2], []byte{0, 4}) {
		t.Fatalf("connection frame=%x err=%v", connectionFrame, err)
	}
	request := (&byteWriter{}).raw([]byte{titleUtilitiesService}).uint8(titleUtilitiesGetServerTime).bytes()
	encrypted, err := encryptLobbyRequest(request, sessionKey, 0)
	if err != nil {
		t.Fatal(err)
	}
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	reply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, reply, 0, 1, 1, 1)
	environment.state.mu.RLock()
	registration := environment.state.lobbyConnections[userID]
	environment.state.mu.RUnlock()
	if registration == nil || registration.identity.name() != "RestoredPlayer" {
		t.Fatal("lobby login ticket did not restore the authenticated identity")
	}
}

func TestLobbyHeartbeatPreservesFraming(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	sessionKey, _ := authenticateTestClient(t, environment, 0x1020304050607081)
	connection := openLobbyClient(t, environment, sessionKey)
	defer connection.Close()
	login := append(lobbyConnectPreamble(lobbyMessageLimit), plainFrame(testLobbyLogin(nil, 0, 0))...)
	if err := writeAll(connection, login); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(connection); err != nil {
		t.Fatal(err)
	}
	if err := writeAll(connection, make([]byte, 4)); err != nil {
		t.Fatal(err)
	}
	heartbeat := make([]byte, 4)
	if _, err := io.ReadFull(connection, heartbeat); err != nil || !bytes.Equal(heartbeat, make([]byte, 4)) {
		t.Fatalf("heartbeat=%x err=%v", heartbeat, err)
	}
	request := (&byteWriter{}).raw([]byte{titleUtilitiesService}).uint8(titleUtilitiesGetServerTime).bytes()
	encrypted, _ := encryptLobbyRequest(request, sessionKey, 0)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	reply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, reply, 0, 1, 1, 1)
}

func TestAuthPublishFindDelete(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	sessionKey, _ := authenticateTestClient(t, environment, 0x0123456789ABCDEF)
	descriptor := matchmakingDescriptor{[]byte{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, 1, 2, 3, 4, 0x1122334455667788, "TestPlayer", 5, 6, -7}
	connection := openLobbyClient(t, environment, sessionKey)
	defer connection.Close()
	create := descriptor.writePublish((&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingCreate)).bytes()
	encrypted, _ := encryptLobbyRequest(create, sessionKey, 0)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	connectionFrame, err := readTestFrame(connection)
	if err != nil || !bytes.Equal(connectionFrame[:2], []byte{0, 4}) {
		t.Fatalf("connection frame=%x err=%v", connectionFrame, err)
	}
	createReply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, createReply, 0, 1, 1, 1)
	sessionID, err := createReply.reader.blob()
	if err != nil || len(sessionID) != 8 {
		t.Fatalf("session=%x err=%v", sessionID, err)
	}

	find := (&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingFind).uint32(1).uint32(0).uint32(50).bytes()
	encrypted, _ = encryptLobbyRequest(find, sessionKey, 1)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	findReply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, findReply, 0, 1, 1, 1)
	commonAddress, _ := findReply.reader.blob()
	foundSessionID, _ := findReply.reader.blob()
	if !bytes.Equal(commonAddress, descriptor.commonAddress) || !bytes.Equal(foundSessionID, sessionID) {
		t.Fatalf("found address=%x session=%x", commonAddress, foundSessionID)
	}
	baseA, _ := findReply.reader.uint32()
	baseB, _ := findReply.reader.uint32()
	serverField, _ := findReply.reader.uint32()
	gameA, _ := findReply.reader.uint32()
	gameB, _ := findReply.reader.uint32()
	playerID, _ := findReply.reader.uint64()
	playerName, _ := findReply.reader.string()
	gameC, _ := findReply.reader.uint32()
	gameD, _ := findReply.reader.uint32()
	gameE, _ := findReply.reader.int32()
	if baseA != 1 || baseB != 2 || serverField != 0 || gameA != 3 || gameB != 4 || playerID != descriptor.playerID || playerName != descriptor.playerName ||
		gameC != 5 || gameD != 6 || gameE != -7 || findReply.reader.remaining() != 0 {
		t.Fatal("search descriptor did not round-trip")
	}
	updated := descriptor
	updated.playerName = "UpdatedPlayer"
	updateRequest := updated.writePublish((&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingUpdate).blob(sessionID)).bytes()
	encrypted, _ = encryptLobbyRequest(updateRequest, sessionKey, 2)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	updateReply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, updateReply, 0, 1, 0, 0)
	encrypted, _ = encryptLobbyRequest(find, sessionKey, 3)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	updatedReply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	updatedReply.reader.blob()
	updatedReply.reader.blob()
	updatedReply.reader.uint32()
	updatedReply.reader.uint32()
	updatedReply.reader.uint32()
	updatedReply.reader.uint32()
	updatedReply.reader.uint32()
	updatedReply.reader.uint64()
	updatedName, err := updatedReply.reader.string()
	if err != nil || updatedName != updated.playerName {
		t.Fatalf("updated name=%q err=%v", updatedName, err)
	}

	deleteRequest := (&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingDelete).blob(sessionID).bytes()
	encrypted, _ = encryptLobbyRequest(deleteRequest, sessionKey, 4)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	deleteReply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, deleteReply, 0, 1, 0, 0)
	encrypted, _ = encryptLobbyRequest(find, sessionKey, 5)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	emptyReply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, emptyReply, 0, 1, 0, 0)
}

func TestTypedFindReturnsMatchingInProgressSession(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	hostKey, hostID := authenticateTestClient(t, environment, 0x0123456789ABCDEF)
	guestKey, _ := authenticateTestClient(t, environment, 0x0123456789ABCDE0)
	const mapHash = uint32(0xef3be7a8)
	descriptor := matchmakingDescriptor{
		commonAddress: []byte{1, 2, 3, 4},
		baseB:         4,
		gameA:         mapHash,
		gameB:         2,
		playerID:      hostID,
		playerName:    "ActiveHost",
		gameD:         mapHash,
		gameE:         17,
	}
	host := openLobbyClient(t, environment, hostKey)
	defer host.Close()
	create := descriptor.writePublish((&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingCreate)).bytes()
	encrypted, err := encryptLobbyRequest(create, hostKey, 0)
	if err != nil {
		t.Fatal(err)
	}
	if err := writeAll(host, encrypted); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(host); err != nil {
		t.Fatal(err)
	}
	createReply, err := readTestTaskReply(host)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, createReply, 0, 1, 1, 1)
	sessionID, err := createReply.reader.blob()
	if err != nil {
		t.Fatal(err)
	}

	guest := openLobbyClient(t, environment, guestKey)
	defer guest.Close()
	find := (&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingFind).
		uint32(1).uint32(0).uint32(50).uint32(mapHash).int32(1).bytes()
	encrypted, err = encryptLobbyRequest(find, guestKey, 0)
	if err != nil {
		t.Fatal(err)
	}
	if err := writeAll(guest, encrypted); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(guest); err != nil {
		t.Fatal(err)
	}
	findReply, err := readTestTaskReply(guest)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, findReply, 0, 1, 1, 1)
	if _, err := findReply.reader.blob(); err != nil {
		t.Fatal(err)
	}
	foundSessionID, err := findReply.reader.blob()
	if err != nil {
		t.Fatal(err)
	}
	findReply.reader.uint32()
	findReply.reader.uint32()
	findReply.reader.uint32()
	foundMapHash, _ := findReply.reader.uint32()
	findReply.reader.uint32()
	findReply.reader.uint64()
	findReply.reader.string()
	findReply.reader.uint32()
	findReply.reader.uint32()
	foundState, _ := findReply.reader.int32()
	if !bytes.Equal(foundSessionID, sessionID) || foundMapHash != mapHash || foundState != 17 || findReply.reader.remaining() != 0 {
		t.Fatalf("session=%x map=%08x state=%d remaining=%d", foundSessionID, foundMapHash, foundState, findReply.reader.remaining())
	}
}

func TestDisconnectRemovesOwnedSession(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	sessionKey, userID := authenticateTestClient(t, environment, 0x0A0B0C0D0E0F1011)
	connection := openLobbyClient(t, environment, sessionKey)
	descriptor := matchmakingDescriptor{[]byte{1, 2, 3}, 1, 2, 3, 4, userID, "CleanupHost", 5, 6, 7}
	create := descriptor.writePublish((&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingCreate)).bytes()
	encrypted, _ := encryptLobbyRequest(create, sessionKey, 0)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(connection); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestTaskReply(connection); err != nil {
		t.Fatal(err)
	}
	if len(environment.state.findSessions()) != 1 {
		t.Fatal("session was not published")
	}
	connection.Close()
	deadline := time.Now().Add(time.Second)
	for time.Now().Before(deadline) && len(environment.state.findSessions()) != 0 {
		time.Sleep(10 * time.Millisecond)
	}
	if len(environment.state.findSessions()) != 0 {
		t.Fatal("owned session survived disconnect")
	}
}

func TestFixturePeerPushLayout(t *testing.T) {
	fixture := &fixturePeer{address: &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 23456}, advertisedHost: "127.0.0.1"}
	state := newServerState(0, fixture)
	owner, err := state.createIdentity(0x1122334455667788)
	if err != nil {
		t.Fatal(err)
	}
	serverSide, clientSide := net.Pipe()
	defer serverSide.Close()
	defer clientSide.Close()
	connection := &lobbyConnection{conn: serverSide, address: serverSide.RemoteAddr()}
	state.registerLobby(owner, connection)
	result := make(chan bool, 1)
	go func() { result <- state.announceFixturePeer(owner) }()
	frame, err := readTestFrame(clientSide)
	if err != nil || !<-result {
		t.Fatalf("fixture push failed: %v", err)
	}
	if !bytes.Equal(frame[:2], []byte{0, 2}) {
		t.Fatalf("fixture frame=%x", frame)
	}
	r := newByteReader(frame[2:])
	kind, _ := r.uint32()
	sender, _ := r.uint64()
	name, _ := r.string()
	recipient, _ := r.uint64()
	announcement, _ := r.blob()
	if kind != 7 || sender != state.fixtureUserID || name != "FixturePeer" || recipient != owner.userID ||
		!bytes.Equal(announcement, fixture.announcement()) || r.remaining() != 0 {
		t.Fatal("fixture push layout mismatch")
	}
}

func TestMatchmakingResultsPreservePublicationOrder(t *testing.T) {
	state := newServerState(0, nil)
	firstOwner, err := state.createIdentity(0x1122334455667788)
	if err != nil {
		t.Fatal(err)
	}
	secondOwner, err := state.createIdentity(0x1122334455667789)
	if err != nil {
		t.Fatal(err)
	}
	firstID, err := state.createSession(firstOwner, matchmakingDescriptor{playerID: firstOwner.userID, playerName: "First"})
	if err != nil {
		t.Fatal(err)
	}
	secondID, err := state.createSession(secondOwner, matchmakingDescriptor{playerID: secondOwner.userID, playerName: "Second"})
	if err != nil {
		t.Fatal(err)
	}
	sessions := state.findSessions()
	if len(sessions) != 2 || !bytes.Equal(sessions[0].sessionID, firstID) || !bytes.Equal(sessions[1].sessionID, secondID) {
		t.Fatalf("publication order changed: %+v", sessions)
	}
	if !state.deleteSession(firstOwner, firstID) {
		t.Fatal("owner could not delete session")
	}
	sessions = state.findSessions()
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, secondID) {
		t.Fatalf("session order was not updated after deletion: %+v", sessions)
	}
}

func TestMatchmakingFindFiltersMapModeAndRequester(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 0, 0, 0, time.UTC)
	state.now = func() time.Time { return now }
	requester, _ := state.createIdentity(1)
	kinoHost, _ := state.createIdentity(2)
	ascensionHost, _ := state.createIdentity(3)
	selfHost, _ := state.createIdentity(1)
	fullHost, _ := state.createIdentity(4)
	inProgressHost, _ := state.createIdentity(5)
	markTestLobbiesActive(state, kinoHost, ascensionHost, selfHost, fullHost, inProgressHost)
	kino := matchmakingDescriptor{baseB: 4, gameA: 0x7c998956, gameD: 0x7c998956, gameE: 1, playerID: kinoHost.userID, playerName: "Kino"}
	ascension := matchmakingDescriptor{baseB: 4, gameA: 0xef3be7a8, gameD: 0xef3be7a8, gameE: 1, playerID: ascensionHost.userID, playerName: "Ascension"}
	self := matchmakingDescriptor{baseB: 4, gameA: 0xef3be7a8, gameD: 0xef3be7a8, gameE: 1, playerID: requester.userID, playerName: "Self"}
	full := matchmakingDescriptor{baseB: 4, gameA: 0xef3be7a8, gameB: 4, gameD: 0xef3be7a8, gameE: 1, playerID: fullHost.userID, playerName: "Full"}
	inProgress := matchmakingDescriptor{baseB: 4, gameA: 0xef3be7a8, gameB: 1, gameD: 0xef3be7a8, gameE: 17, playerID: inProgressHost.userID, playerName: "InProgress"}
	if _, err := state.createSession(kinoHost, kino); err != nil {
		t.Fatal(err)
	}
	ascensionID, err := state.createSession(ascensionHost, ascension)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := state.createSession(selfHost, self); err != nil {
		t.Fatal(err)
	}
	if _, err := state.createSession(fullHost, full); err != nil {
		t.Fatal(err)
	}
	inProgressID, err := state.createSession(inProgressHost, inProgress)
	if err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{limit: 50, hasLimit: true, mapHash: 0xef3be7a8, hasMapHash: true, mode: 1, hasMode: true}
	sessions := state.findSessionsFor(requester, criteria)
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, ascensionID) {
		t.Fatalf("waiting session was not preferred: %+v", sessions)
	}
	ascension.gameB = 4
	if err := state.updateSession(ascensionHost, ascensionID, ascension); err != nil {
		t.Fatal(err)
	}
	now = now.Add(failedJoinCooldown + time.Second)
	sessions = state.findSessionsFor(requester, criteria)
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, inProgressID) {
		t.Fatalf("in-progress fallback was not used while waiting room was full: %+v", sessions)
	}
	inProgress.gameB = 4
	if err := state.updateSession(inProgressHost, inProgressID, inProgress); err != nil {
		t.Fatal(err)
	}
	now = now.Add(failedJoinCooldown + time.Second)
	sessions = state.findSessionsFor(requester, criteria)
	if len(sessions) != 0 {
		t.Fatalf("full waiting and active rooms were returned: %+v", sessions)
	}
	inProgress.gameB = 3
	if err := state.updateSession(inProgressHost, inProgressID, inProgress); err != nil {
		t.Fatal(err)
	}
	now = now.Add(failedJoinCooldown + time.Second)
	sessions = state.findSessionsFor(requester, criteria)
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, inProgressID) {
		t.Fatalf("in-progress fallback did not reopen after a slot opened: %+v", sessions)
	}
}

func TestMapVoteSearchCanJoinAnyMap(t *testing.T) {
	state := newServerState(0, nil)
	requester, _ := state.createIdentity(1)
	kinoHost, _ := state.createIdentity(2)
	ascensionHost, _ := state.createIdentity(3)
	markTestLobbiesActive(state, kinoHost, ascensionHost)
	kinoID, _ := state.createSession(kinoHost, matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 2, gameD: 0x7c998956, gameE: 17,
		playerID: kinoHost.userID, playerName: "Kino",
	})
	ascensionID, _ := state.createSession(ascensionHost, matchmakingDescriptor{
		baseB: 4, gameA: 0xef3be7a8, gameB: 2, gameD: 0xef3be7a8, gameE: 17,
		playerID: ascensionHost.userID, playerName: "Ascension",
	})
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: matchmakingAnyMapHash, hasMapHash: true, mode: 1, hasMode: true,
	}
	sessions := state.findSessionsFor(requester, criteria)
	if len(sessions) != 2 || !bytes.Equal(sessions[0].sessionID, kinoID) || !bytes.Equal(sessions[1].sessionID, ascensionID) {
		t.Fatalf("map-vote search did not preserve arbitrary active games: %+v", sessions)
	}
}

func TestProductionDeleteRepublishDropsExpiredReservationAndPreservesMap(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 37, 8, 0, time.UTC)
	state.now = func() time.Time { return now }
	host, _ := state.createIdentity(100)
	initialGuest, _ := state.createIdentity(101)
	lateGuest, _ := state.createIdentity(102)
	markTestLobbiesActive(state, host, initialGuest, lateGuest)
	waiting := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 1,
		playerID: host.userID, playerName: "Host",
	}
	waitingID, err := state.createSession(host, waiting)
	if err != nil {
		t.Fatal(err)
	}
	state.recordJoinAttempt(string(waitingID), initialGuest)
	now = now.Add(28 * time.Second)
	if !state.deleteSession(host, waitingID) {
		t.Fatal("host could not delete waiting room")
	}
	now = now.Add(22 * time.Second)
	if !state.deleteSession(host, waitingID) {
		t.Fatal("repeated native delete was not idempotent")
	}
	republished := waiting
	republished.gameA = matchmakingVoteRoomHash
	republished.gameD = matchmakingVoteRoomHash
	activeID, err := state.createSession(host, republished)
	if err != nil {
		t.Fatal(err)
	}
	active, inferred, ok := state.sessionSnapshot(activeID)
	if !ok || !inferred {
		t.Fatal("delete-without-search republish was not recognized as an active game")
	}
	if !active.inProgress() || active.gameA != waiting.gameA || active.gameD != waiting.gameD {
		t.Fatalf("active descriptor state=%d map=%08x/%08x", active.gameE, active.gameA, active.gameD)
	}
	if active.reportedPlayers() != 1 {
		t.Fatalf("active roster=%d, want host-reported roster without expired reservation", active.reportedPlayers())
	}
	now = now.Add(10 * time.Second)
	if !state.deleteSession(host, activeID) {
		t.Fatal("host could not refresh active room")
	}
	activeID, err = state.createSession(host, republished)
	if err != nil {
		t.Fatal(err)
	}
	active, inferred, ok = state.sessionSnapshot(activeID)
	if !ok || !inferred || active.reportedPlayers() != 1 {
		t.Fatalf("active refresh changed host-reported roster: inferred=%t players=%d", inferred, active.reportedPlayers())
	}
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: waiting.gameA, hasMapHash: true, mode: 1, hasMode: true,
	}
	sessions := state.findSessionsFor(lateGuest, criteria)
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, activeID) {
		t.Fatalf("late guest did not receive active republish: %+v", sessions)
	}
}

func TestSearchBetweenDeleteAndRepublishRemainsWaiting(t *testing.T) {
	state := newServerState(0, nil)
	host, _ := state.createIdentity(100)
	markTestLobbiesActive(state, host)
	kino := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 1,
		playerID: host.userID, playerName: "Host",
	}
	sessionID, err := state.createSession(host, kino)
	if err != nil {
		t.Fatal(err)
	}
	if !state.deleteSession(host, sessionID) {
		t.Fatal("host could not delete old map room")
	}
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: 0xef3be7a8, hasMapHash: true, mode: 1, hasMode: true,
	}
	state.findSessionsFor(host, criteria)
	ascension := kino
	ascension.gameA = criteria.mapHash
	ascension.gameD = criteria.mapHash
	newID, err := state.createSession(host, ascension)
	if err != nil {
		t.Fatal(err)
	}
	published, inferred, ok := state.sessionSnapshot(newID)
	if !ok || inferred || published.inProgress() {
		t.Fatal("ordinary map browsing was misclassified as an active game")
	}
	if published.gameA != ascension.gameA {
		t.Fatalf("browsed room map=%08x", published.gameA)
	}
}

func TestInferredActiveRosterUsesExpiringReservations(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 0, 0, 0, time.UTC)
	state.now = func() time.Time { return now }
	host, _ := state.createIdentity(100)
	firstGuest, _ := state.createIdentity(101)
	secondGuest, _ := state.createIdentity(102)
	thirdGuest, _ := state.createIdentity(103)
	markTestLobbiesActive(state, host, firstGuest, secondGuest, thirdGuest)
	waiting := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 1,
		playerID: host.userID, playerName: "Host",
	}
	waitingID, _ := state.createSession(host, waiting)
	state.recordJoinAttempt(string(waitingID), firstGuest)
	if !state.deleteSession(host, waitingID) {
		t.Fatal("host could not start game")
	}
	activeID, _ := state.createSession(host, waiting)
	state.recordJoinAttempt(string(activeID), secondGuest)
	state.recordJoinAttempt(string(activeID), thirdGuest)
	active, inferred, ok := state.sessionSnapshot(activeID)
	if !ok || !inferred || active.reportedPlayers() != 1 {
		t.Fatalf("pending reservations changed host-reported roster: inferred=%t players=%d", inferred, active.reportedPlayers())
	}
	state.mu.RLock()
	reserved := state.reservedSlotsLocked(string(activeID), state.sessions[string(activeID)])
	state.mu.RUnlock()
	if reserved != 3 {
		t.Fatalf("active game reserved=%d slots, want three pending joiners", reserved)
	}
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: waiting.gameA, hasMapHash: true, mode: 1, hasMode: true,
	}
	observer, _ := state.createIdentity(104)
	markTestLobbiesActive(state, observer)
	if len(state.findSessionsFor(observer, criteria)) != 0 {
		t.Fatal("active game with all available slots reserved was still searchable")
	}
	now = now.Add(joinAttemptTTL + time.Second)
	if len(state.findSessionsFor(observer, criteria)) != 1 {
		t.Fatal("active game did not reopen after its unconfirmed reservations expired")
	}
	state.mu.RLock()
	reserved = state.reservedSlotsLocked(string(activeID), state.sessions[string(activeID)])
	state.mu.RUnlock()
	if reserved != 0 {
		t.Fatalf("active game retained %d expired reservation(s)", reserved)
	}
}

func TestTypedFindGarbageCollectsSessionWithoutConnectedHost(t *testing.T) {
	state := newServerState(0, nil)
	requester, _ := state.createIdentity(1)
	host, _ := state.createIdentity(2)
	if _, err := state.createSession(host, matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 17,
		playerID: host.userID, playerName: "Disconnected",
	}); err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{limit: 50, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true}
	if len(state.findSessionsFor(requester, criteria)) != 0 {
		t.Fatal("session without a connected host was returned")
	}
	if len(state.findSessions()) != 0 {
		t.Fatal("session without a connected host was not garbage collected")
	}
}

func TestJoinAttemptsHideRetriedAndReservedSessions(t *testing.T) {
	state := newServerState(0, nil)
	host, _ := state.createIdentity(100)
	firstGuest, _ := state.createIdentity(101)
	secondGuest, _ := state.createIdentity(102)
	markTestLobbiesActive(state, host)
	descriptor := matchmakingDescriptor{baseB: 4, gameA: 0x7c998956, gameB: 3, gameD: 0x7c998956, gameE: 17, playerID: host.userID, playerName: "Host"}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{limit: 50, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true}
	if len(state.findSessionsFor(firstGuest, criteria)) != 1 {
		t.Fatal("guest could not see fresh session")
	}
	state.recordJoinAttempt(string(sessionID), firstGuest)
	if len(state.findSessionsFor(secondGuest, criteria)) != 0 {
		t.Fatal("another guest was offered the last reserved slot")
	}
	if len(state.findSessionsFor(firstGuest, criteria)) != 0 {
		t.Fatal("guest was offered the same session immediately after a join attempt")
	}
	if len(state.findSessionsFor(secondGuest, criteria)) != 1 {
		t.Fatal("failed join did not release the reserved slot")
	}
}

func TestSilentWaitingJoinReservationExpires(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 0, 0, 0, time.UTC)
	state.now = func() time.Time { return now }
	host, _ := state.createIdentity(100)
	firstGuest, _ := state.createIdentity(101)
	secondGuest, _ := state.createIdentity(102)
	markTestLobbiesActive(state, host)
	descriptor := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 3, gameD: 0x7c998956, gameE: 1,
		playerID: host.userID, playerName: "Host",
	}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	state.recordJoinAttempt(string(sessionID), firstGuest)
	now = now.Add(joinAttemptTTL + time.Second)
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: descriptor.gameA, hasMapHash: true, mode: 1, hasMode: true,
	}
	if len(state.findSessionsFor(secondGuest, criteria)) != 1 {
		t.Fatal("expired waiting-room reservation continued to consume the last slot")
	}
}

func TestRepeatedSearchCoolsDownOnlyTheFirstOfferedRoomForThatClient(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 0, 0, 0, time.UTC)
	state.now = func() time.Time { return now }
	host, _ := state.createIdentity(100)
	failedGuest, _ := state.createIdentity(101)
	otherGuest, _ := state.createIdentity(102)
	markTestLobbiesActive(state, host)
	descriptor := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 17,
		playerID: host.userID, playerName: "Host",
	}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: descriptor.gameA, hasMapHash: true, mode: 1, hasMode: true,
	}
	sessions := state.findSessionsFor(failedGuest, criteria)
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, sessionID) {
		t.Fatalf("initial room offer missing: %+v", sessions)
	}
	now = now.Add(2 * time.Second)
	if len(state.findSessionsFor(failedGuest, criteria)) != 0 {
		t.Fatal("rapid repeat search did not cool down the previously offered room")
	}
	if len(state.findSessionsFor(otherGuest, criteria)) != 1 {
		t.Fatal("one client's cooldown hid the room from another client")
	}
	now = now.Add(failedJoinCooldown - time.Second)
	if len(state.findSessionsFor(failedGuest, criteria)) != 0 {
		t.Fatal("failed guest's cooldown expired too early")
	}
	now = now.Add(2 * time.Second)
	if len(state.findSessionsFor(failedGuest, criteria)) != 1 {
		t.Fatal("failed guest's room did not reappear after the cooldown")
	}
}

func TestRepeatedSearchProgressesToNextOfferedRoom(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 0, 0, 0, time.UTC)
	state.now = func() time.Time { return now }
	firstHost, _ := state.createIdentity(100)
	secondHost, _ := state.createIdentity(101)
	guest, _ := state.createIdentity(102)
	markTestLobbiesActive(state, firstHost, secondHost)
	descriptor := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 17,
	}
	descriptor.playerID = firstHost.userID
	descriptor.playerName = "First"
	firstID, err := state.createSession(firstHost, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	descriptor.playerID = secondHost.userID
	descriptor.playerName = "Second"
	secondID, err := state.createSession(secondHost, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{
		limit: 50, hasLimit: true, mapHash: descriptor.gameA, hasMapHash: true, mode: 1, hasMode: true,
	}
	sessions := state.findSessionsFor(guest, criteria)
	if len(sessions) != 2 || !bytes.Equal(sessions[0].sessionID, firstID) {
		t.Fatalf("first room was not the initial offer: %+v", sessions)
	}
	now = now.Add(2 * time.Second)
	sessions = state.findSessionsFor(guest, criteria)
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, secondID) {
		t.Fatalf("repeat search did not progress to the next room: %+v", sessions)
	}
}

func TestFailedJoinersGetCooldownAndUnreachableSessionIsCollectedAtThreshold(t *testing.T) {
	state := newServerState(0, nil)
	now := time.Date(2026, 7, 23, 12, 0, 0, 0, time.UTC)
	state.now = func() time.Time { return now }
	host, _ := state.createIdentity(100)
	firstGuest, _ := state.createIdentity(101)
	secondGuest, _ := state.createIdentity(102)
	thirdGuest, _ := state.createIdentity(103)
	fourthGuest, _ := state.createIdentity(104)
	markTestLobbiesActive(state, host)
	descriptor := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 17,
		playerID: host.userID, playerName: "Host",
	}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{limit: 50, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true}
	guests := []*identity{firstGuest, secondGuest, thirdGuest, fourthGuest}
	for index, guest := range guests {
		sessions := state.findSessionsFor(guest, criteria)
		if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, sessionID) {
			t.Fatalf("guest %d was not initially offered the room: %+v", index+1, sessions)
		}
		now = now.Add(time.Second)
		if len(state.findSessionsFor(guest, criteria)) != 0 {
			t.Fatalf("guest %d was offered the same room after its failed join", index+1)
		}
		if index < unreachableJoinFailures-1 && len(state.findSessions()) != 1 {
			t.Fatalf("session was collected after only %d independent join failure(s)", index+1)
		}
	}
	if len(state.findSessions()) != 0 {
		t.Fatal("unreachable session remained stored after garbage collection")
	}
}

func TestRosterGrowthConfirmsPendingJoin(t *testing.T) {
	state := newServerState(0, nil)
	host, _ := state.createIdentity(100)
	firstGuest, _ := state.createIdentity(101)
	secondGuest, _ := state.createIdentity(102)
	markTestLobbiesActive(state, host)
	descriptor := matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 2, gameD: 0x7c998956, gameE: 17,
		playerID: host.userID, playerName: "Host",
	}
	sessionID, err := state.createSession(host, descriptor)
	if err != nil {
		t.Fatal(err)
	}
	state.recordJoinAttempt(string(sessionID), firstGuest)
	descriptor.gameB = 3
	if err := state.updateSession(host, sessionID, descriptor); err != nil {
		t.Fatal(err)
	}
	criteria := matchmakingFindCriteria{limit: 50, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true}
	if len(state.findSessionsFor(secondGuest, criteria)) != 1 {
		t.Fatal("confirmed join continued reserving the room's remaining slot")
	}
	state.mu.RLock()
	pending := len(state.joinAttempts[string(sessionID)])
	state.mu.RUnlock()
	if pending != 0 {
		t.Fatalf("confirmed join left %d pending reservation(s)", pending)
	}
}

func TestRouteGlobalMessageRecordsJoinAttemptForRegisteredHost(t *testing.T) {
	for _, test := range []struct {
		name               string
		descriptorPlayerID uint64
	}{
		{"descriptor player", 100},
		{"authenticated owner when descriptor player is zero", 0},
	} {
		t.Run(test.name, func(t *testing.T) {
			state := newServerState(0, nil)
			host, _ := state.createIdentity(100)
			guest, _ := state.createIdentity(101)
			descriptor := matchmakingDescriptor{
				baseB: 4, gameA: 0x7c998956, gameD: 0x7c998956, gameE: 1,
				playerID: test.descriptorPlayerID, playerName: "Host",
			}
			if _, err := state.createSession(host, descriptor); err != nil {
				t.Fatal(err)
			}
			serverSide, clientSide := net.Pipe()
			defer serverSide.Close()
			defer clientSide.Close()
			connection := &lobbyConnection{conn: serverSide, address: serverSide.RemoteAddr()}
			state.registerLobby(host, connection)
			readDone := make(chan error, 1)
			go func() {
				_, err := readTestFrame(clientSide)
				readDone <- err
			}()
			if !state.routeGlobalMessage(guest, host.userID, []byte("C127.0.0.1:1#127.0.0.1:1?1")) {
				t.Fatal("global message was not delivered")
			}
			if err := <-readDone; err != nil {
				t.Fatal(err)
			}
			criteria := matchmakingFindCriteria{
				limit: 50, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true,
			}
			if len(state.findSessionsFor(guest, criteria)) != 0 {
				t.Fatal("guest was offered a session it just attempted through global message routing")
			}
		})
	}
}

func TestPeerJoinAnnouncementRecognition(t *testing.T) {
	if !isPeerJoinAnnouncement([]byte("C127.0.0.1:1#127.0.0.1:1?1")) {
		t.Fatal("native peer join announcement was not recognized")
	}
	if isPeerJoinAnnouncement([]byte("D127.0.0.1:1")) || isPeerJoinAnnouncement([]byte("C")) || isPeerJoinAnnouncement(nil) {
		t.Fatal("non-join global message was treated as a join announcement")
	}
}

func TestSessionMutationRequiresOwner(t *testing.T) {
	state := newServerState(0, nil)
	owner, _ := state.createIdentity(1)
	other, _ := state.createIdentity(2)
	sessionID, err := state.createSession(owner, matchmakingDescriptor{playerID: owner.userID, playerName: "Original"})
	if err != nil {
		t.Fatal(err)
	}
	if err := state.updateSession(other, sessionID, matchmakingDescriptor{playerID: other.userID, playerName: "Hijacked"}); err == nil {
		t.Fatal("non-owner updated a session")
	}
	if state.deleteSession(other, sessionID) {
		t.Fatal("non-owner deleted a session")
	}
	if len(state.findSessions()) != 1 || state.findSessions()[0].descriptor.playerName != "Original" {
		t.Fatal("unauthorized mutation changed the session")
	}
	if err := state.updateSession(owner, sessionID, matchmakingDescriptor{playerID: owner.userID, playerName: "Updated"}); err != nil {
		t.Fatal(err)
	}
	if owner.name() != "Updated" {
		t.Fatalf("owner name=%q", owner.name())
	}
	if !state.deleteSession(owner, sessionID) {
		t.Fatal("owner could not delete session")
	}
	if !state.deleteSession(owner, sessionID) {
		t.Fatal("repeated delete was not idempotent")
	}
	if err := state.updateSession(owner, sessionID, matchmakingDescriptor{playerID: owner.userID, playerName: "Gone"}); err != nil {
		t.Fatalf("update of missing session was not idempotent: %v", err)
	}
}

func TestSessionStorageMatchesPythonBehavior(t *testing.T) {
	state := newServerState(0, nil)
	var firstOwner *identity
	for index := 0; index < 300; index++ {
		owner, _ := state.createIdentity(uint64(index + 1))
		if index == 0 {
			firstOwner = owner
		}
		if _, err := state.createSession(owner, matchmakingDescriptor{playerID: owner.userID, playerName: "Player"}); err != nil {
			t.Fatal(err)
		}
	}
	if len(state.findSessions()) != 300 {
		t.Fatalf("session count=%d", len(state.findSessions()))
	}
	if len(state.findSessions(2)) != 2 {
		t.Fatal("limited search cloned the wrong number of sessions")
	}
	if len(state.findSessions(0)) != 0 {
		t.Fatal("zero-limit search returned sessions")
	}
	large := matchmakingDescriptor{commonAddress: make([]byte, 4096), playerID: 99, playerName: strings.Repeat("P", 4096)}
	first := state.findSessions()[0]
	if err := state.updateSession(firstOwner, first.sessionID, large); err != nil {
		t.Fatal(err)
	}
	updated := state.findSessions()[0].descriptor
	if len(updated.commonAddress) != len(large.commonAddress) || updated.playerName != large.playerName || updated.playerID != 99 {
		t.Fatal("descriptor was capped or rewritten")
	}
}

func TestCreateSessionReplacesPreviousOwnedSession(t *testing.T) {
	state := newServerState(0, nil)
	owner, _ := state.createIdentity(1)
	if _, err := state.createSession(owner, matchmakingDescriptor{playerID: owner.userID, playerName: "Old"}); err != nil {
		t.Fatal(err)
	}
	secondID, err := state.createSession(owner, matchmakingDescriptor{playerID: owner.userID, playerName: "New"})
	if err != nil {
		t.Fatal(err)
	}
	sessions := state.findSessions()
	if len(sessions) != 1 || !bytes.Equal(sessions[0].sessionID, secondID) || sessions[0].descriptor.playerName != "New" {
		t.Fatalf("owned sessions were not replaced: %+v", sessions)
	}
}

func TestAuthSessionsRemainAvailable(t *testing.T) {
	state := newServerState(0, nil)
	for index := 0; index < 100; index++ {
		_, err := state.createIdentityForSource(uint64(index+1), "127.0.0.1")
		if err != nil {
			t.Fatal(err)
		}
	}
	state.mu.RLock()
	count := len(state.identities)
	firstID := state.identities[0].userID
	lastID := state.identities[len(state.identities)-1].userID
	state.mu.RUnlock()
	if count != 100 || firstID != 1 || lastID != 100 {
		t.Fatalf("count=%d first=%d last=%d", count, firstID, lastID)
	}
}

func TestAuthenticationRetryPreservesUserIdentity(t *testing.T) {
	state := newServerState(0, nil)
	first, err := state.createIdentityForSource(0x1122334455667788, "127.0.0.1")
	if err != nil {
		t.Fatal(err)
	}
	sessionID, err := state.createSession(first, matchmakingDescriptor{playerID: first.userID, playerName: "Original"})
	if err != nil {
		t.Fatal(err)
	}
	second, err := state.createIdentityForSource(0x1122334455667788, "127.0.0.1")
	if err != nil {
		t.Fatal(err)
	}
	if first.userID != 0x1122334455667788 || second.userID != first.userID || second.principal != first.principal {
		t.Fatalf("first=%016x second=%016x", first.userID, second.userID)
	}
	if err := state.updateSession(second, sessionID, matchmakingDescriptor{playerID: second.userID, playerName: "Retried"}); err != nil {
		t.Fatalf("reauthenticated owner could not update session: %v", err)
	}
	third, err := state.createIdentityForSource(0x1122334455667788, "127.0.0.2")
	if err != nil {
		t.Fatalf("cross-source authentication failed: %v", err)
	}
	if third.principal != first.principal {
		t.Fatal("cross-source authentication changed the logical principal")
	}
	if err := state.updateSession(third, sessionID, matchmakingDescriptor{playerID: third.userID, playerName: "CrossSource"}); err != nil {
		t.Fatalf("cross-source owner could not update session: %v", err)
	}
	if !state.deleteSession(third, sessionID) {
		t.Fatal("cross-source owner could not delete session")
	}
}

func TestEncryptedLobbyAuthenticationWorksAcrossSources(t *testing.T) {
	state := newServerState(0, nil)
	value, err := state.createIdentityForSource(0x1122334455667788, "192.0.2.1")
	if err != nil {
		t.Fatal(err)
	}
	request := (&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingFind).bytes()
	framed, err := encryptLobbyRequest(request, value.sessionKey, 0)
	if err != nil {
		t.Fatal(err)
	}
	matched, _, _, err := state.identifyLobby(framed[4:], "198.51.100.1")
	if err != nil {
		t.Fatal(err)
	}
	if matched != value || value.source != "192.0.2.1" {
		t.Fatal("cross-source lobby authentication failed or mutated the identity")
	}
}

func TestRegisterLobbySupersedesPreviousConnection(t *testing.T) {
	state := newServerState(0, nil)
	owner, err := state.createIdentity(1)
	if err != nil {
		t.Fatal(err)
	}
	firstServer, firstClient := net.Pipe()
	secondServer, secondClient := net.Pipe()
	defer firstClient.Close()
	defer secondServer.Close()
	defer secondClient.Close()
	first := &lobbyConnection{conn: firstServer, address: firstServer.RemoteAddr()}
	second := &lobbyConnection{conn: secondServer, address: secondServer.RemoteAddr()}
	state.registerLobby(owner, first)
	state.registerLobby(owner, second)
	var value [1]byte
	if _, err := firstClient.Read(value[:]); err == nil {
		t.Fatal("superseded lobby connection remained open")
	}
	state.mu.RLock()
	registration := state.lobbyConnections[owner.userID]
	state.mu.RUnlock()
	if registration == nil || registration.identity != owner || registration.connection != second {
		t.Fatal("new lobby connection was not registered")
	}
}

func TestLobbySupersessionInterruptsBlockedWrite(t *testing.T) {
	state := newServerState(0, nil)
	owner, err := state.createIdentity(1)
	if err != nil {
		t.Fatal(err)
	}
	firstServer, firstClient := net.Pipe()
	defer firstClient.Close()
	secondServer, secondClient := net.Pipe()
	defer secondServer.Close()
	defer secondClient.Close()
	first := &lobbyConnection{conn: firstServer, address: firstServer.RemoteAddr()}
	second := &lobbyConnection{conn: secondServer, address: secondServer.RemoteAddr()}
	state.registerLobby(owner, first)
	writeDone := make(chan error, 1)
	go func() { writeDone <- first.send(make([]byte, 1024*1024)) }()
	time.Sleep(20 * time.Millisecond)
	superseded := make(chan struct{})
	go func() {
		state.registerLobby(owner, second)
		close(superseded)
	}()
	select {
	case <-superseded:
	case <-time.After(time.Second):
		t.Fatal("lobby supersession blocked behind socket write")
	}
	select {
	case err := <-writeDone:
		if err == nil {
			t.Fatal("blocked write succeeded after connection close")
		}
	case <-time.After(time.Second):
		t.Fatal("blocked socket write was not interrupted")
	}
}

func TestTCPFrameUsesSingleMaximumSize(t *testing.T) {
	server, client := net.Pipe()
	writeDone := make(chan error, 1)
	body := make([]byte, maxTCPFrameSize)
	body[0] = 1
	go func() {
		writeDone <- writeAll(client, frame(body))
	}()
	result, err := readTCPFrame(server, false, maxTCPFrameSize)
	if err != nil {
		t.Fatal(err)
	}
	if len(result.body) != maxTCPFrameSize {
		t.Fatalf("frame size=%d", len(result.body))
	}
	if err := <-writeDone; err != nil {
		t.Fatal(err)
	}
	server.Close()
	client.Close()

	server, client = net.Pipe()
	writeDone = make(chan error, 1)
	header := make([]byte, 4)
	binary.LittleEndian.PutUint32(header, maxTCPFrameSize+1)
	go func() {
		writeDone <- writeAll(client, header)
	}()
	if _, err := readTCPFrame(server, false, maxTCPFrameSize); err == nil {
		t.Fatal("frame above the common maximum was accepted")
	}
	if err := <-writeDone; err != nil {
		t.Fatal(err)
	}
	server.Close()
	client.Close()
}

func TestWriteAllWithTimeoutInterruptsBlockedWriter(t *testing.T) {
	server, client := net.Pipe()
	defer server.Close()
	defer client.Close()
	started := time.Now()
	err := writeAllWithTimeout(server, make([]byte, 1024), 20*time.Millisecond)
	if err == nil {
		t.Fatal("blocked write did not time out")
	}
	if time.Since(started) > time.Second {
		t.Fatal("blocked write exceeded its deadline")
	}
}

func TestSessionDescriptorPreservesPublishedPlayerID(t *testing.T) {
	state := newServerState(0, nil)
	owner, _ := state.createIdentity(2)
	if _, err := state.createSession(owner, matchmakingDescriptor{playerID: 99, playerName: "Owner"}); err != nil {
		t.Fatal(err)
	}
	sessions := state.findSessions()
	if len(sessions) != 1 || sessions[0].descriptor.playerID != 99 {
		t.Fatalf("published player=%d", sessions[0].descriptor.playerID)
	}
}

func TestFallbackAuthenticationMatchesPythonBehavior(t *testing.T) {
	state := newServerState(0, nil)
	server := &tcpServer{state: state}
	for _, payload := range [][]byte{nil, {0}, {99, 1, 2, 3}} {
		left, right := net.Pipe()
		done := make(chan error, 1)
		go func() {
			done <- server.handleAuth(left, payload)
		}()
		reply, err := readTestFrame(right)
		if err != nil {
			t.Fatal(err)
		}
		if len(reply) < 2 || reply[0] != 0 || reply[1] != 17 {
			t.Fatalf("fallback auth reply=%x", reply)
		}
		if err := <-done; err != nil {
			t.Fatal(err)
		}
		left.Close()
		right.Close()
	}
	state.mu.RLock()
	count := len(state.identities)
	state.mu.RUnlock()
	if count != 3 {
		t.Fatalf("fallback auth allocated %d identities", count)
	}
}

func TestTCPServerShutdownClosesIdleClients(t *testing.T) {
	state := newServerState(0, nil)
	server, err := newTCPServer("127.0.0.1", 0, state)
	if err != nil {
		t.Fatal(err)
	}
	served := make(chan error, 1)
	go func() { served <- server.serve() }()
	connection, err := net.DialTimeout("tcp4", server.address().String(), time.Second)
	if err != nil {
		server.close()
		t.Fatal(err)
	}
	defer connection.Close()
	deadline := time.Now().Add(time.Second)
	for {
		server.mu.Lock()
		count := len(server.connections)
		server.mu.Unlock()
		if count == 1 {
			break
		}
		if time.Now().After(deadline) {
			server.close()
			t.Fatal("server did not register the idle client")
		}
		time.Sleep(time.Millisecond)
	}
	closed := make(chan struct{})
	go func() {
		server.close()
		close(closed)
	}()
	select {
	case <-closed:
	case <-time.After(time.Second):
		t.Fatal("server shutdown waited on an idle client")
	}
	if err := <-served; err != nil {
		t.Fatal(err)
	}
}

func TestConcurrentClientsShareMatchmakingState(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	hostName := "HostPlayer"
	guestName := "GuestPlayer"
	hostID := binary.LittleEndian.Uint64(tiger192([]byte(strings.ToLower(hostName)))[:8])
	guestID := binary.LittleEndian.Uint64(tiger192([]byte(strings.ToLower(guestName)))[:8])
	hostKey, hostID := authenticateTestClient(t, environment, hostID)
	guestKey, guestID := authenticateTestClient(t, environment, guestID)
	descriptor := matchmakingDescriptor{[]byte{1, 2, 3, 4}, 10, 20, 30, 40, hostID, hostName, 50, 60, 70}
	host := openLobbyClient(t, environment, hostKey)
	defer host.Close()
	guest := openLobbyClient(t, environment, guestKey)
	defer guest.Close()

	create := descriptor.writePublish((&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingCreate)).bytes()
	encrypted, _ := encryptLobbyRequest(create, hostKey, 0)
	if err := writeAll(host, encrypted); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(host); err != nil {
		t.Fatal(err)
	}
	createReply, err := readTestTaskReply(host)
	if err != nil {
		t.Fatal(err)
	}
	sessionID, _ := createReply.reader.blob()
	find := (&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingFind).uint32(1).uint32(0).uint32(50).bytes()
	encrypted, _ = encryptLobbyRequest(find, guestKey, 0)
	if err := writeAll(guest, encrypted); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(guest); err != nil {
		t.Fatal(err)
	}
	found, err := readTestTaskReply(guest)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, found, 0, 1, 1, 1)
	found.reader.blob()
	foundSession, _ := found.reader.blob()
	if !bytes.Equal(foundSession, sessionID) {
		t.Fatal("guest found a different session")
	}

	announcement := []byte("C203.0.113.10:20001#192.168.1.10:20001?20001")
	message := (&byteWriter{}).raw([]byte{messagingService}).uint8(messagingSendGlobal).uint64(hostID).blob(announcement).bytes()
	encrypted, _ = encryptLobbyRequest(message, guestKey, 1)
	if err := writeAll(guest, encrypted); err != nil {
		t.Fatal(err)
	}
	messageReply, err := readTestTaskReply(guest)
	if err != nil {
		t.Fatal(err)
	}
	assertTaskShape(t, messageReply, 0, 1, 0, 0)
	push, err := readTestFrame(host)
	if err != nil {
		t.Fatal(err)
	}
	r := newByteReader(push[2:])
	kind, _ := r.uint32()
	sender, _ := r.uint64()
	name, _ := r.string()
	recipient, _ := r.uint64()
	pushedAnnouncement, _ := r.blob()
	if !bytes.Equal(push[:2], []byte{0, 2}) || kind != 7 || sender != guestID || !strings.HasPrefix(name, "LocalPlayer") || recipient != hostID ||
		!bytes.Equal(pushedAnnouncement, announcement) || r.remaining() != 0 {
		t.Fatal("global message push mismatch")
	}
}
