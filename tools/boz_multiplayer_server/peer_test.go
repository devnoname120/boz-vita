package main

import (
	"bytes"
	"encoding/binary"
	"net"
	"strconv"
	"testing"
	"time"
)

func TestFixturePeerEndpointAndReliableAck(t *testing.T) {
	checksumInput := []byte{0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x04, 0x22, 0xe3, 0x1c, 0x7b}
	if checksum := reliableChecksum(checksumInput); checksum != 0x26C51CCB {
		t.Fatalf("checksum=%08x", checksum)
	}
	fixture, err := newFixturePeer("127.0.0.1", 0, "")
	if err != nil {
		t.Fatal(err)
	}
	fixture.start()
	defer fixture.close()
	connection, err := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer connection.Close()
	if err := connection.SetDeadline(time.Now().Add(2 * time.Second)); err != nil {
		t.Fatal(err)
	}
	token := []byte{0x78, 0x56, 0x34, 0x12}
	probe := append(append([]byte(nil), endpointProbe...), token...)
	probe = append(probe, make([]byte, 4)...)
	if _, err := connection.WriteToUDP(probe, fixture.address); err != nil {
		t.Fatal(err)
	}
	buffer := make([]byte, 64)
	size, _, err := connection.ReadFromUDP(buffer)
	if err != nil || !bytes.Equal(buffer[:size], endpointReply) {
		t.Fatalf("endpoint reply=%x err=%v", buffer[:size], err)
	}

	payload := []byte("fixture payload")
	header := make([]byte, 11)
	header[0] = 2
	binary.BigEndian.PutUint32(header[5:9], 7)
	binary.BigEndian.PutUint16(header[9:11], uint16(len(payload)))
	packet := append(append([]byte(nil), header...), payload...)
	var checksum [4]byte
	binary.LittleEndian.PutUint32(checksum[:], reliableChecksum(packet))
	packet = append(packet, checksum[:]...)
	if _, err := connection.WriteToUDP(append(token, packet...), fixture.address); err != nil {
		t.Fatal(err)
	}
	size, _, err = connection.ReadFromUDP(buffer)
	if err != nil || !bytes.Equal(buffer[:size], reliableControl(token, 7, true)) {
		t.Fatalf("reliable ack=%x err=%v", buffer[:size], err)
	}
	deadline := time.Now().Add(time.Second)
	for time.Now().Before(deadline) && len(fixture.payloadSnapshot()) == 0 {
		time.Sleep(10 * time.Millisecond)
	}
	payloads := fixture.payloadSnapshot()
	if len(payloads) != 1 || payloads[0].sequence != 7 || !bytes.Equal(payloads[0].payload, payload) {
		t.Fatalf("fixture payloads=%+v", payloads)
	}
}

func TestFixturePeerAnnouncementOverride(t *testing.T) {
	fixture, err := newFixturePeer("127.0.0.1", 0, "192.168.1.10")
	if err != nil {
		t.Fatal(err)
	}
	defer fixture.close()
	port := strconv.Itoa(fixture.address.Port)
	want := []byte("C192.168.1.10:" + port + "#192.168.1.10:" + port + "?" + port)
	if !bytes.Equal(fixture.announcement(), want) {
		t.Fatalf("announcement=%q want=%q", fixture.announcement(), want)
	}
}

func TestFixturePayloadCaptureIsBounded(t *testing.T) {
	fixture := &fixturePeer{}
	payload := bytes.Repeat([]byte{1}, 8192)
	for index := 0; index < maxFixturePayloads*2; index++ {
		fixture.recordPayload(uint32(index), payload)
	}
	stored := fixture.payloadSnapshot()
	if len(stored) > maxFixturePayloads || fixture.payloadBytes > maxFixturePayloadBytes {
		t.Fatalf("payloads=%d bytes=%d", len(stored), fixture.payloadBytes)
	}
}
