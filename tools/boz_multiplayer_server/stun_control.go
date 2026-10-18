package main

import (
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"net"
	"sync"
	"time"
)

const (
	stunControlMagic                = "BSC1"
	stunControlVersion         byte = 1
	stunControlSendResponse         = 1
	stunControlHeaderSize           = 24
	maxStunControlResponseSize      = 65535
	stunControlDialTimeout          = 2 * time.Second
	stunControlRetryInterval        = time.Second
	stunControlWriteTimeout         = time.Second
	stunControlResponseTTL          = 2 * time.Second
)

var errSTUNControlUnavailable = errors.New("STUN control connection is unavailable")

type stunEndpointID byte

const (
	stunEndpointPrimaryPort stunEndpointID = iota + 1
	stunEndpointPrimarySecondaryPort
	stunEndpointPeerPort
	stunEndpointPeerSecondaryPort
)

func (id stunEndpointID) valid() bool {
	return id >= stunEndpointPrimaryPort && id <= stunEndpointPeerSecondaryPort
}

func (id stunEndpointID) String() string {
	switch id {
	case stunEndpointPrimaryPort:
		return "primary:stun-port"
	case stunEndpointPrimarySecondaryPort:
		return "primary:secondary-port"
	case stunEndpointPeerPort:
		return "peer:stun-port"
	case stunEndpointPeerSecondaryPort:
		return "peer:secondary-port"
	default:
		return fmt.Sprintf("unknown:%d", id)
	}
}

type stunControlCommand struct {
	endpoint      stunEndpointID
	clientAddress *net.UDPAddr
	expiresAt     time.Time
	response      []byte
}

type stunControlLink struct {
	conn      net.Conn
	done      chan struct{}
	closeOnce sync.Once
	writeMu   sync.Mutex
}

func newSTUNControlLink(connection net.Conn) *stunControlLink {
	return &stunControlLink{conn: connection, done: make(chan struct{})}
}

func (l *stunControlLink) close() {
	l.closeOnce.Do(func() {
		_ = l.conn.Close()
		close(l.done)
	})
}

func (l *stunControlLink) send(command stunControlCommand) error {
	frame, err := encodeSTUNControlCommand(command)
	if err != nil {
		return err
	}
	l.writeMu.Lock()
	defer l.writeMu.Unlock()
	return writeAllWithTimeout(l.conn, frame, stunControlWriteTimeout)
}

// stunControlPeer deliberately relies on FRP for authentication and encryption.
// Both exposed ends are restricted to loopback addresses.
type stunControlPeer struct {
	handler func(stunControlCommand)

	mu        sync.Mutex
	link      *stunControlLink
	listener  net.Listener
	closed    bool
	stop      chan struct{}
	closeOnce sync.Once
	wg        sync.WaitGroup
}

func newSTUNControlPeer(handler func(stunControlCommand)) *stunControlPeer {
	return &stunControlPeer{handler: handler, stop: make(chan struct{})}
}

func validateSTUNControlAddress(address string) error {
	host, portText, err := net.SplitHostPort(address)
	if err != nil {
		return fmt.Errorf("invalid STUN control address %q: %w", address, err)
	}
	ip := net.ParseIP(host)
	if ip == nil || ip.To4() == nil || !ip.IsLoopback() {
		return fmt.Errorf("STUN control address must use an IPv4 loopback address, got %q", address)
	}
	port, err := net.LookupPort("tcp", portText)
	if err != nil || port == 0 {
		return fmt.Errorf("STUN control address must include a non-zero TCP port, got %q", address)
	}
	return nil
}

func (p *stunControlPeer) startListener(address string) error {
	if err := validateSTUNControlAddress(address); err != nil {
		return err
	}
	listener, err := net.Listen("tcp4", address)
	if err != nil {
		return err
	}
	p.mu.Lock()
	if p.closed || p.listener != nil {
		p.mu.Unlock()
		_ = listener.Close()
		return errors.New("STUN control listener is already configured")
	}
	p.listener = listener
	p.mu.Unlock()
	p.wg.Add(1)
	go p.acceptLoop(listener)
	return nil
}

func (p *stunControlPeer) listenerAddress() net.Addr {
	p.mu.Lock()
	defer p.mu.Unlock()
	if p.listener == nil {
		return nil
	}
	return p.listener.Addr()
}

func (p *stunControlPeer) startDialer(address string) error {
	if err := validateSTUNControlAddress(address); err != nil {
		return err
	}
	p.mu.Lock()
	closed := p.closed
	p.mu.Unlock()
	if closed {
		return net.ErrClosed
	}
	p.wg.Add(1)
	go p.dialLoop(address)
	return nil
}

func (p *stunControlPeer) acceptLoop(listener net.Listener) {
	defer p.wg.Done()
	for {
		connection, err := listener.Accept()
		if err != nil {
			if errors.Is(err, net.ErrClosed) || p.isClosed() {
				return
			}
			serverLog.warning("STUN control accept failed: %v", err)
			continue
		}
		address, ok := connection.RemoteAddr().(*net.TCPAddr)
		if !ok || !address.IP.IsLoopback() {
			serverLog.warning("rejected non-loopback STUN control connection from %s", connection.RemoteAddr())
			_ = connection.Close()
			continue
		}
		if p.attach(connection) != nil {
			serverLog.info("STUN control accepted connection from %s", connection.RemoteAddr())
		}
	}
}

func (p *stunControlPeer) dialLoop(address string) {
	defer p.wg.Done()
	for {
		connection, err := net.DialTimeout("tcp4", address, stunControlDialTimeout)
		if err != nil {
			serverLog.warning("STUN control connection failed address=%s retry_ms=%d: %v",
				address, stunControlRetryInterval.Milliseconds(), err)
			if !p.waitRetry() {
				return
			}
			continue
		}
		link := p.attach(connection)
		if link == nil {
			return
		}
		serverLog.info("STUN control connected to %s", address)
		select {
		case <-link.done:
			if !p.waitRetry() {
				return
			}
		case <-p.stop:
			return
		}
	}
}

func (p *stunControlPeer) waitRetry() bool {
	timer := time.NewTimer(stunControlRetryInterval)
	defer timer.Stop()
	select {
	case <-timer.C:
		return !p.isClosed()
	case <-p.stop:
		return false
	}
}

func (p *stunControlPeer) attach(connection net.Conn) *stunControlLink {
	link := newSTUNControlLink(connection)
	p.mu.Lock()
	if p.closed {
		p.mu.Unlock()
		link.close()
		return nil
	}
	previous := p.link
	p.link = link
	p.mu.Unlock()
	if previous != nil {
		previous.close()
	}
	p.wg.Add(1)
	go p.readLoop(link)
	return link
}

func (p *stunControlPeer) readLoop(link *stunControlLink) {
	defer p.wg.Done()
	defer func() {
		serverLog.info("STUN control disconnected remote=%s", link.conn.RemoteAddr())
		p.detach(link)
	}()
	for {
		command, err := readSTUNControlCommand(link.conn)
		if err != nil {
			if !errors.Is(err, io.EOF) && !errors.Is(err, net.ErrClosed) && !p.isClosed() {
				serverLog.warning("STUN control connection closed: %v", err)
			}
			return
		}
		if time.Now().After(command.expiresAt) {
			serverLog.info("STUN control response discarded endpoint=%s client=%s reason=expired overdue_ms=%d",
				command.endpoint, command.clientAddress, time.Since(command.expiresAt).Milliseconds())
			serverLog.debugf("discarded expired STUN control response endpoint=%s client=%s", command.endpoint, command.clientAddress)
			continue
		}
		p.handler(command)
	}
}

func (p *stunControlPeer) detach(link *stunControlLink) {
	link.close()
	p.mu.Lock()
	if p.link == link {
		p.link = nil
	}
	p.mu.Unlock()
}

func (p *stunControlPeer) send(command stunControlCommand) error {
	p.mu.Lock()
	link := p.link
	p.mu.Unlock()
	if link == nil {
		return errSTUNControlUnavailable
	}
	if err := link.send(command); err != nil {
		p.detach(link)
		return err
	}
	return nil
}

func (p *stunControlPeer) ready() bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.link != nil
}

func (p *stunControlPeer) waitReady(timeout time.Duration) bool {
	deadline := time.Now().Add(timeout)
	for {
		if p.ready() {
			return true
		}
		if time.Now().After(deadline) {
			return false
		}
		time.Sleep(10 * time.Millisecond)
	}
}

func (p *stunControlPeer) isClosed() bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.closed
}

func (p *stunControlPeer) close() {
	p.closeOnce.Do(func() {
		p.mu.Lock()
		p.closed = true
		listener := p.listener
		link := p.link
		p.listener = nil
		p.link = nil
		p.mu.Unlock()
		close(p.stop)
		if listener != nil {
			_ = listener.Close()
		}
		if link != nil {
			link.close()
		}
		p.wg.Wait()
	})
}

func encodeSTUNControlCommand(command stunControlCommand) ([]byte, error) {
	if command.clientAddress == nil || command.expiresAt.IsZero() {
		return nil, errors.New("invalid STUN control response")
	}
	ip := command.clientAddress.IP.To4()
	if !command.endpoint.valid() || ip == nil || ip.IsUnspecified() || command.clientAddress.Port <= 0 || command.clientAddress.Port > 65535 ||
		!validSTUNResponse(command.response) || len(command.response) > maxStunControlResponseSize {
		return nil, errors.New("invalid STUN control response")
	}
	body := make([]byte, stunControlHeaderSize+len(command.response))
	copy(body[:4], stunControlMagic)
	body[4] = stunControlVersion
	body[5] = stunControlSendResponse
	body[6] = byte(command.endpoint)
	binary.BigEndian.PutUint64(body[8:16], uint64(command.expiresAt.UnixMilli()))
	copy(body[16:20], ip)
	binary.BigEndian.PutUint16(body[20:22], uint16(command.clientAddress.Port))
	binary.BigEndian.PutUint16(body[22:24], uint16(len(command.response)))
	copy(body[24:], command.response)
	frame := make([]byte, 4+len(body))
	binary.BigEndian.PutUint32(frame[:4], uint32(len(body)))
	copy(frame[4:], body)
	return frame, nil
}

func readSTUNControlCommand(connection net.Conn) (stunControlCommand, error) {
	var command stunControlCommand
	var sizeBytes [4]byte
	if _, err := io.ReadFull(connection, sizeBytes[:]); err != nil {
		return command, err
	}
	size := int(binary.BigEndian.Uint32(sizeBytes[:]))
	if size < stunControlHeaderSize || size > stunControlHeaderSize+maxStunControlResponseSize {
		return command, errors.New("invalid STUN control frame size")
	}
	body := make([]byte, size)
	if _, err := io.ReadFull(connection, body); err != nil {
		return command, err
	}
	if string(body[:4]) != stunControlMagic || body[4] != stunControlVersion || body[5] != stunControlSendResponse {
		return command, errors.New("invalid STUN control frame header")
	}
	command.endpoint = stunEndpointID(body[6])
	if !command.endpoint.valid() {
		return command, errors.New("invalid STUN control endpoint")
	}
	responseSize := int(binary.BigEndian.Uint16(body[22:24]))
	if responseSize != len(body)-stunControlHeaderSize {
		return command, errors.New("invalid STUN control response length")
	}
	command.clientAddress = &net.UDPAddr{IP: net.IPv4(body[16], body[17], body[18], body[19]), Port: int(binary.BigEndian.Uint16(body[20:22]))}
	if command.clientAddress.IP.IsUnspecified() || command.clientAddress.Port == 0 {
		return command, errors.New("invalid STUN control client port")
	}
	command.expiresAt = time.UnixMilli(int64(binary.BigEndian.Uint64(body[8:16])))
	command.response = append([]byte(nil), body[stunControlHeaderSize:]...)
	if !validSTUNResponse(command.response) {
		return command, errors.New("invalid STUN control response payload")
	}
	return command, nil
}

func validSTUNResponse(response []byte) bool {
	if len(response) < 20 {
		return false
	}
	messageType := binary.BigEndian.Uint16(response[:2])
	if messageType != 0x0101 && messageType != 0x0111 {
		return false
	}
	return int(binary.BigEndian.Uint16(response[2:4])) == len(response)-20
}
