package main

import (
	"bytes"
	"encoding/binary"
	"net"
	"strconv"
	"strings"
	"testing"
	"time"
)

func parseSTUNAttributes(message []byte) map[uint16][]byte {
	attributes := make(map[uint16][]byte)
	if len(message) < 20 {
		return attributes
	}
	end := 20 + int(binary.BigEndian.Uint16(message[2:4]))
	if end > len(message) {
		return attributes
	}
	for offset := 20; offset+4 <= end; {
		kind := binary.BigEndian.Uint16(message[offset : offset+2])
		size := int(binary.BigEndian.Uint16(message[offset+2 : offset+4]))
		valueStart := offset + 4
		valueEnd := valueStart + size
		if valueEnd > end {
			break
		}
		attributes[kind] = append([]byte(nil), message[valueStart:valueEnd]...)
		offset = valueStart + ((size + 3) &^ 3)
	}
	return attributes
}

func listenTestUDP(t *testing.T) *net.UDPConn {
	t.Helper()
	connection, err := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	if err := connection.SetDeadline(time.Now().Add(2 * time.Second)); err != nil {
		connection.Close()
		t.Fatal(err)
	}
	return connection
}

func stunBindingRequest(transactionID []byte, changeFlags uint32) []byte {
	request := make([]byte, 20)
	binary.BigEndian.PutUint16(request[:2], 1)
	copy(request[4:20], transactionID)
	if changeFlags == 0 {
		return request
	}
	value := make([]byte, 4)
	binary.BigEndian.PutUint32(value, changeFlags)
	attribute := make([]byte, 8)
	binary.BigEndian.PutUint16(attribute[:2], 3)
	binary.BigEndian.PutUint16(attribute[2:4], uint16(len(value)))
	copy(attribute[4:], value)
	binary.BigEndian.PutUint16(request[2:4], uint16(len(attribute)))
	return append(request, attribute...)
}

func exchangeSTUN(t *testing.T, connection *net.UDPConn, destination *net.UDPAddr, request []byte) ([]byte, *net.UDPAddr) {
	t.Helper()
	if err := connection.SetReadDeadline(time.Now().Add(2 * time.Second)); err != nil {
		t.Fatal(err)
	}
	if _, err := connection.WriteToUDP(request, destination); err != nil {
		t.Fatal(err)
	}
	response := make([]byte, 512)
	size, source, err := connection.ReadFromUDP(response)
	if err != nil {
		t.Fatal(err)
	}
	return response[:size], source
}

func stunAttributeAddress(t *testing.T, value []byte) *net.UDPAddr {
	t.Helper()
	if len(value) != 8 || value[1] != 1 {
		t.Fatalf("invalid STUN address attribute=%x", value)
	}
	return &net.UDPAddr{IP: append(net.IP(nil), value[4:8]...), Port: int(binary.BigEndian.Uint16(value[2:4]))}
}

func requireUDPAddress(t *testing.T, name string, got, want *net.UDPAddr) {
	t.Helper()
	if got == nil || want == nil || got.Port != want.Port || !got.IP.Equal(want.IP) {
		t.Fatalf("%s got=%s want=%s", name, got, want)
	}
}

func TestSTUNBindingResponse(t *testing.T) {
	output := captureServerLog(t)
	environment := newTestEnvironment(t)
	defer environment.close()
	connection := listenTestUDP(t)
	defer connection.Close()
	transactionID := make([]byte, 16)
	for index := range transactionID {
		transactionID[index] = byte(index)
	}
	response, _ := exchangeSTUN(t, connection, environment.udp.address(), stunBindingRequest(transactionID, 0))
	if binary.BigEndian.Uint16(response[:2]) != 0x0101 || !bytes.Equal(response[4:20], transactionID) ||
		int(binary.BigEndian.Uint16(response[2:4])) != len(response)-20 {
		t.Fatalf("invalid STUN response: %x", response)
	}
	attributes := parseSTUNAttributes(response)
	if len(attributes) != 3 || len(attributes[1]) != 8 || len(attributes[4]) != 8 || len(attributes[5]) != 8 {
		t.Fatalf("attributes=%v", attributes)
	}
	if !net.IP(attributes[1][4:8]).Equal(net.IPv4(127, 0, 0, 1)) || binary.BigEndian.Uint16(attributes[1][2:4]) == 0 {
		t.Fatalf("mapped=%x", attributes[1])
	}
	environment.close()
	logs := output.String()
	if !strings.Contains(logs, "STUN response queued") ||
		!strings.Contains(logs, "transaction=000102030405060708090a0b0c0d0e0f") ||
		!strings.Contains(logs, "route=local_udp") {
		t.Fatalf("missing STUN diagnostic fields in:\n%s", logs)
	}
}

func TestSTUNRFC3489SecondaryAddressAndChangeRequests(t *testing.T) {
	udp, err := newUDPControlServerWithSecondary("127.0.0.1", 0, 0, net.IPv4(127, 0, 0, 2))
	if err != nil {
		t.Fatal(err)
	}
	done := make(chan error, 1)
	go func() { done <- udp.serve() }()
	defer func() {
		udp.close()
		if err := <-done; err != nil {
			t.Error(err)
		}
	}()
	if len(udp.endpoints) != 4 || udp.primary.changeIP == nil || udp.primary.changePort == nil || udp.primary.changeIPPort == nil {
		t.Fatalf("incomplete RFC3489 endpoint grid: %+v", udp)
	}
	connection := listenTestUDP(t)
	defer connection.Close()

	check := func(name string, requestEndpoint, expectedEndpoint *stunEndpoint, changeFlags uint32, sequence byte) {
		transactionID := make([]byte, 16)
		transactionID[15] = sequence
		response, source := exchangeSTUN(t, connection, requestEndpoint.localAddress(), stunBindingRequest(transactionID, changeFlags))
		if binary.BigEndian.Uint16(response[:2]) != 0x0101 || !bytes.Equal(response[4:20], transactionID) {
			t.Fatalf("%s response=%x", name, response)
		}
		attributes := parseSTUNAttributes(response)
		requireUDPAddress(t, name+" packet source", source, expectedEndpoint.localAddress())
		requireUDPAddress(t, name+" source address", stunAttributeAddress(t, attributes[4]), expectedEndpoint.localAddress())
		requireUDPAddress(t, name+" changed address", stunAttributeAddress(t, attributes[5]), expectedEndpoint.changeIPPort.localAddress())
	}

	primary := udp.primary
	check("normal", primary, primary, 0, 1)
	check("change IP and port", primary, primary.changeIPPort, 0x06, 2)
	check("change port", primary, primary.changePort, 0x02, 3)
	check("change IP", primary, primary.changeIP, 0x04, 4)
	check("binding to changed address", primary.changeIPPort, primary.changeIPPort, 0, 5)
}

func reserveTestUDPPort(t *testing.T) int {
	t.Helper()
	connection, err := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 0})
	if err != nil {
		t.Fatal(err)
	}
	port := connection.LocalAddr().(*net.UDPAddr).Port
	if err := connection.Close(); err != nil {
		t.Fatal(err)
	}
	return port
}

func reserveTestTCPPort(t *testing.T) int {
	t.Helper()
	listener, err := net.ListenTCP("tcp4", &net.TCPAddr{IP: net.IPv4(127, 0, 0, 2), Port: 0})
	if err != nil {
		t.Fatal(err)
	}
	port := listener.Addr().(*net.TCPAddr).Port
	if err := listener.Close(); err != nil {
		t.Fatal(err)
	}
	return port
}

func TestSTUNControlCommandRoundTrip(t *testing.T) {
	left, right := net.Pipe()
	defer left.Close()
	defer right.Close()
	command := stunControlCommand{
		endpoint:      stunEndpointPeerSecondaryPort,
		clientAddress: &net.UDPAddr{IP: net.IPv4(203, 0, 113, 55), Port: 51000},
		expiresAt:     time.Now().Add(time.Second).Round(time.Millisecond),
		response:      stunBindingSuccessResponseForTest([]byte{1, 2, 3, 4}),
	}
	result := make(chan error, 1)
	go func() {
		frame, err := encodeSTUNControlCommand(command)
		if err == nil {
			_, err = left.Write(frame)
		}
		result <- err
	}()
	got, err := readSTUNControlCommand(right)
	if err != nil {
		t.Fatal(err)
	}
	if err := <-result; err != nil {
		t.Fatal(err)
	}
	if got.endpoint != command.endpoint || !sameEndpoint(got.clientAddress, command.clientAddress) || !bytes.Equal(got.response, command.response) ||
		got.expiresAt.UnixMilli() != command.expiresAt.UnixMilli() {
		t.Fatalf("round trip=%+v want=%+v", got, command)
	}
}

func stunBindingSuccessResponseForTest(transactionID []byte) []byte {
	response := make([]byte, 20)
	binary.BigEndian.PutUint16(response[:2], 0x0101)
	copy(response[4:], transactionID)
	return response
}

func TestSTUNDistributedTopologyForwardsCrossHostResponses(t *testing.T) {
	primaryPort := reserveTestUDPPort(t)
	secondaryPort := reserveTestUDPPort(t)
	for secondaryPort == primaryPort {
		secondaryPort = reserveTestUDPPort(t)
	}
	primary, err := newUDPControlServerWithPeer("127.0.0.1", primaryPort, secondaryPort, net.IPv4(127, 0, 0, 1), net.IPv4(127, 0, 0, 2), true)
	if err != nil {
		t.Fatal(err)
	}
	secondary, err := newUDPControlServerWithPeer("127.0.0.2", primaryPort, secondaryPort, net.IPv4(127, 0, 0, 2), net.IPv4(127, 0, 0, 1), false)
	if err != nil {
		primary.close()
		t.Fatal(err)
	}
	secondaryControl := newSTUNControlPeer(secondary.handleSTUNControlCommand)
	secondary.setControl(secondaryControl)
	controlPort := reserveTestTCPPort(t)
	if err := secondaryControl.startListener(net.JoinHostPort("127.0.0.2", strconv.Itoa(controlPort))); err != nil {
		primary.close()
		secondary.close()
		t.Fatal(err)
	}
	primaryControl := newSTUNControlPeer(primary.handleSTUNControlCommand)
	primary.setControl(primaryControl)
	if err := primaryControl.startDialer(secondaryControl.listenerAddress().String()); err != nil {
		primary.close()
		secondary.close()
		t.Fatal(err)
	}
	if !primaryControl.waitReady(2*time.Second) || !secondaryControl.waitReady(2*time.Second) {
		primary.close()
		secondary.close()
		t.Fatal("STUN control peers did not connect")
	}
	primaryDone := make(chan error, 1)
	secondaryDone := make(chan error, 1)
	go func() { primaryDone <- primary.serve() }()
	go func() { secondaryDone <- secondary.serve() }()
	defer func() {
		primary.close()
		secondary.close()
		if err := <-primaryDone; err != nil {
			t.Error(err)
		}
		if err := <-secondaryDone; err != nil {
			t.Error(err)
		}
	}()

	connection := listenTestUDP(t)
	defer connection.Close()
	check := func(name string, destination, expectedSource, expectedChanged *stunEndpoint, changeFlags uint32, sequence byte) {
		t.Helper()
		transactionID := make([]byte, 16)
		transactionID[15] = sequence
		response, source := exchangeSTUN(t, connection, destination.localAddress(), stunBindingRequest(transactionID, changeFlags))
		if binary.BigEndian.Uint16(response[:2]) != 0x0101 || !bytes.Equal(response[4:20], transactionID) {
			t.Fatalf("%s response=%x", name, response)
		}
		attributes := parseSTUNAttributes(response)
		requireUDPAddress(t, name+" packet source", source, expectedSource.localAddress())
		requireUDPAddress(t, name+" source address", stunAttributeAddress(t, attributes[4]), expectedSource.localAddress())
		requireUDPAddress(t, name+" changed address", stunAttributeAddress(t, attributes[5]), expectedChanged.localAddress())
	}

	primaryPortEndpoint := primary.endpointByID[stunEndpointPrimaryPort]
	primarySecondaryEndpoint := primary.endpointByID[stunEndpointPrimarySecondaryPort]
	peerPortEndpoint := secondary.endpointByID[stunEndpointPeerPort]
	peerSecondaryEndpoint := secondary.endpointByID[stunEndpointPeerSecondaryPort]
	check("primary normal", primaryPortEndpoint, primaryPortEndpoint, peerSecondaryEndpoint, 0, 1)
	check("primary change IP and port", primaryPortEndpoint, peerSecondaryEndpoint, primaryPortEndpoint, 0x06, 2)
	check("primary change IP", primaryPortEndpoint, peerPortEndpoint, primarySecondaryEndpoint, 0x04, 3)
	check("peer normal", peerSecondaryEndpoint, peerSecondaryEndpoint, primaryPortEndpoint, 0, 4)
	check("peer change port", peerSecondaryEndpoint, peerPortEndpoint, primarySecondaryEndpoint, 0x02, 5)
	check("peer change IP", peerSecondaryEndpoint, primarySecondaryEndpoint, peerPortEndpoint, 0x04, 6)
	check("peer change IP and port", peerSecondaryEndpoint, primaryPortEndpoint, peerSecondaryEndpoint, 0x06, 7)
}

func TestDistributedSTUNSeparatesWildcardBindFromPublicAddress(t *testing.T) {
	primaryPort := reserveTestUDPPort(t)
	secondaryPort := reserveTestUDPPort(t)
	for secondaryPort == primaryPort {
		secondaryPort = reserveTestUDPPort(t)
	}
	publicIP := net.IPv4(198, 51, 100, 10)
	peerIP := net.IPv4(198, 51, 100, 11)
	server, err := newUDPControlServerWithPeer("0.0.0.0", primaryPort, secondaryPort, publicIP, peerIP, true)
	if err != nil {
		t.Fatal(err)
	}
	defer server.close()

	primary := server.endpointByID[stunEndpointPrimaryPort]
	primarySecondary := server.endpointByID[stunEndpointPrimarySecondaryPort]
	peer := server.endpointByID[stunEndpointPeerPort]
	if !primary.localAddress().IP.IsUnspecified() || !primarySecondary.localAddress().IP.IsUnspecified() {
		t.Fatalf("local endpoints must use wildcard bind: primary=%s secondary=%s", primary.localAddress(), primarySecondary.localAddress())
	}
	if !primary.publicIP.Equal(publicIP) || !primarySecondary.publicIP.Equal(publicIP) {
		t.Fatalf("local public addresses primary=%s secondary=%s want=%s", primary.publicIP, primarySecondary.publicIP, publicIP)
	}
	if !peer.publicIP.Equal(peerIP) {
		t.Fatalf("peer public address=%s want=%s", peer.publicIP, peerIP)
	}
}
