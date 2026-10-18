package main

import (
	"encoding/binary"
	"fmt"
	"net"
	"sync"
	"time"
)

const (
	reliableChecksumXOR    = 0x04C11DB7
	maxFixturePayloads     = 256
	maxFixturePayloadBytes = 1024 * 1024
)

var (
	endpointProbe = func() []byte {
		value := make([]byte, 4)
		binary.LittleEndian.PutUint32(value, 0x5A484301)
		return value
	}()
	endpointReply = func() []byte {
		value := make([]byte, 4)
		binary.LittleEndian.PutUint32(value, 0x58484B01)
		return value
	}()
)

func reliableChecksum(data []byte) uint32 {
	var total uint32
	wordEnd := len(data) &^ 3
	for offset := 0; offset < wordEnd; offset += 4 {
		total += binary.LittleEndian.Uint32(data[offset : offset+4])
	}
	for _, value := range data[wordEnd:] {
		total += uint32(value)
	}
	return total ^ reliableChecksumXOR
}

func reliableControl(token []byte, sequence uint32, acknowledge bool) []byte {
	flags := byte(8)
	if acknowledge {
		flags = 4
	}
	header := make([]byte, 11)
	header[0] = flags
	binary.BigEndian.PutUint32(header[1:5], sequence)
	result := append(append([]byte(nil), token...), header...)
	var checksum [4]byte
	binary.LittleEndian.PutUint32(checksum[:], reliableChecksum(header))
	return append(result, checksum[:]...)
}

type fixturePayload struct {
	sequence uint32
	payload  []byte
}

type fixturePeer struct {
	conn           *net.UDPConn
	address        *net.UDPAddr
	advertisedHost string
	stop           chan struct{}
	closeOnce      sync.Once
	wg             sync.WaitGroup
	mu             sync.Mutex
	payloads       []fixturePayload
	payloadBytes   int
	dataPackets    uint64
}

func newFixturePeer(bindHost string, port int, advertisedHost string) (*fixturePeer, error) {
	bindIP := net.ParseIP(bindHost)
	if bindIP == nil {
		return nil, fmt.Errorf("invalid fixture bind address %q", bindHost)
	}
	conn, err := net.ListenUDP("udp4", &net.UDPAddr{IP: bindIP, Port: port})
	if err != nil {
		return nil, err
	}
	address := cloneUDPAddress(conn.LocalAddr().(*net.UDPAddr))
	if advertisedHost == "" {
		advertisedHost = address.IP.String()
	}
	return &fixturePeer{conn: conn, address: address, advertisedHost: advertisedHost, stop: make(chan struct{})}, nil
}

func (p *fixturePeer) announcement() []byte {
	return []byte(fmt.Sprintf("C%s:%d#%s:%d?%d", p.advertisedHost, p.address.Port, p.advertisedHost, p.address.Port, p.address.Port))
}

func (p *fixturePeer) start() {
	p.wg.Add(1)
	go p.run()
}

func (p *fixturePeer) close() {
	p.closeOnce.Do(func() {
		close(p.stop)
		_ = p.conn.Close()
		p.wg.Wait()
	})
}

func (p *fixturePeer) payloadSnapshot() []fixturePayload {
	p.mu.Lock()
	defer p.mu.Unlock()
	result := make([]fixturePayload, len(p.payloads))
	for index, payload := range p.payloads {
		result[index] = fixturePayload{payload.sequence, append([]byte(nil), payload.payload...)}
	}
	return result
}

func (p *fixturePeer) recordPayload(sequence uint32, payload []byte) uint64 {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.dataPackets++
	for len(p.payloads) != 0 && (len(p.payloads) >= maxFixturePayloads || p.payloadBytes+len(payload) > maxFixturePayloadBytes) {
		p.payloadBytes -= len(p.payloads[0].payload)
		p.payloads = p.payloads[1:]
	}
	if len(payload) <= maxFixturePayloadBytes {
		copyPayload := append([]byte(nil), payload...)
		p.payloads = append(p.payloads, fixturePayload{sequence, copyPayload})
		p.payloadBytes += len(copyPayload)
	}
	return p.dataPackets
}

func (p *fixturePeer) run() {
	defer p.wg.Done()
	buffer := make([]byte, 65535)
	for {
		_ = p.conn.SetReadDeadline(time.Now().Add(200 * time.Millisecond))
		size, address, err := p.conn.ReadFromUDP(buffer)
		if err != nil {
			if networkError, ok := err.(net.Error); ok && networkError.Timeout() {
				select {
				case <-p.stop:
					return
				default:
					continue
				}
			}
			return
		}
		p.handle(buffer[:size], address)
	}
}

func (p *fixturePeer) handle(data []byte, address *net.UDPAddr) {
	if len(data) >= 12 && string(data[:4]) == string(endpointProbe) {
		_, _ = p.conn.WriteToUDP(endpointReply, address)
		serverLog.info("fixture peer connected from %s token=%x", address, data[4:8])
		return
	}
	if len(data) < 19 {
		return
	}
	token := data[:4]
	packet := data[4:]
	payloadSize := int(binary.BigEndian.Uint16(packet[9:11]))
	packetSize := 15 + payloadSize
	if len(packet) != packetSize {
		return
	}
	expected := binary.LittleEndian.Uint32(packet[11+payloadSize : 15+payloadSize])
	if reliableChecksum(packet[:11+payloadSize]) != expected {
		return
	}
	if packet[0]&2 == 0 {
		return
	}
	sequence := binary.BigEndian.Uint32(packet[5:9])
	payload := packet[11 : 11+payloadSize]
	count := p.recordPayload(sequence, payload)
	_, _ = p.conn.WriteToUDP(reliableControl(token, sequence, true), address)
	if count <= 8 || count%128 == 0 {
		serverLog.debugf("fixture peer data packet=%d sequence=%d bytes=%d", count, sequence, len(payload))
	}
}
