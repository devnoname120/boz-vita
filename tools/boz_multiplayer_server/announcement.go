package main

import (
	"fmt"
	"net"
	"regexp"
	"time"
)

// Android releases announce a join without their addresses ("C#?0"). A host
// ignores such an announcement, so it never contacts the guest, and the join
// works only when the host's NAT accepts packets from strangers. The guest has
// just asked the STUN service for its public address, so the server can add it.
const (
	stunBindingTTL       = time.Minute
	joinSTUNWindow       = 15 * time.Second
	maxSTUNBindingsPerIP = 32
)

type stunBinding struct {
	port int
	at   time.Time
}

var blankJoinAnnouncementPattern = regexp.MustCompile(`(?s)^C#(\?.*)$`)

// noteSTUNBinding records the address that the STUN service saw for a client.
func (s *serverState) noteSTUNBinding(client *net.UDPAddr) {
	ip := client.IP.To4()
	if ip == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	now := s.now()
	for address, bindings := range s.stunBindings {
		// The newest binding comes last.
		if now.Sub(bindings[len(bindings)-1].at) > stunBindingTTL {
			delete(s.stunBindings, address)
		}
	}
	kept := make([]stunBinding, 0, maxSTUNBindingsPerIP)
	for _, binding := range s.stunBindings[ip.String()] {
		if binding.port != client.Port && now.Sub(binding.at) <= stunBindingTTL {
			kept = append(kept, binding)
		}
	}
	if len(kept) >= maxSTUNBindingsPerIP {
		kept = kept[len(kept)-maxSTUNBindingsPerIP+1:]
	}
	s.stunBindings[ip.String()] = append(kept, stunBinding{port: client.Port, at: now})
}

func (p peerAddress) portNumber() int {
	return int(p.port[0]) | int(p.port[1])<<8
}

func (p peerAddress) String() string {
	ip := reverseIPv4(p.ip)
	return fmt.Sprintf("%s:%d", net.IP(ip[:]), p.portNumber())
}

// gamePortLocked finds the public port of a player's game socket. The voice
// socket and other players on the same network use the STUN service as well.
func (s *serverState) gamePortLocked(player *identity, ip [4]byte) (int, bool) {
	now := s.now()
	ownPort := 0
	if own := player.principal.published; own != nil && own.public.ip == reverseIPv4(ip) {
		ownPort = own.public.portNumber()
	}
	claimed := make(map[int]bool)
	alone := true
	for userID, registration := range s.lobbyConnections {
		if userID == player.userID || registration.identity == nil {
			continue
		}
		if other, ok := ipv4Of(registration.identity.sourceAddress()); !ok || other != ip {
			continue
		}
		alone = false
		if principal := registration.identity.principal; principal != nil && principal.published != nil {
			claimed[principal.published.public.portNumber()] = true
		}
	}
	var candidates []int
	for _, binding := range s.stunBindings[net.IP(ip[:]).String()] {
		if now.Sub(binding.at) > joinSTUNWindow {
			continue
		}
		if ownPort != 0 && binding.port == ownPort {
			return ownPort, true
		}
		if !claimed[binding.port] {
			candidates = append(candidates, binding.port)
		}
	}
	if len(candidates) == 0 || !alone && len(candidates) != 1 {
		return 0, false
	}
	return candidates[len(candidates)-1], true
}

// completeJoinAnnouncementLocked adds the addresses to a blank announcement. It
// leaves the announcement as it is unless the addresses are known.
func (s *serverState) completeJoinAnnouncementLocked(sender *identity, host hostAddress, message []byte) ([]byte, bool) {
	parts := blankJoinAnnouncementPattern.FindSubmatch(message)
	if parts == nil || sender.principal == nil {
		return message, false
	}
	ip, ok := ipv4Of(sender.sourceAddress())
	if !ok {
		return message, false
	}
	port, ok := s.gamePortLocked(sender, ip)
	if !ok {
		return message, false
	}
	public := peerAddress{ip: reverseIPv4(ip), port: [2]byte{byte(port), byte(port >> 8)}}
	private := public
	if own := sender.principal.published; own != nil && own.public.ip == public.ip && own.privateIsKnown &&
		own.private.ip[3] != 0 && own.private.ip[3] != 127 {
		private = own.private
	} else if host.public.ip == public.ip {
		// The host would use the private address, which is not known.
		return message, false
	}
	return append([]byte(fmt.Sprintf("C%s#%s", public, private)), parts[1]...), true
}
