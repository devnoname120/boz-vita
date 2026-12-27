package main

import (
	"net"
	"regexp"
	"time"
)

// The iOS release encodes the host address of a room differently from Android
// and Vita. See "iOS Interoperability" in docs/multiplayer-protocol.md. Both
// games read fixed offsets and ignore the size of the blob, so one blob can
// carry the public address for both. Only the private address overlaps, and
// guests use it only when they share the host's public IP address.
const (
	legacyAddressSize         = 0x25
	legacyPublicAddressOffset = 0x1E
	legacyNATTypeOffset       = 0x24
	iosAddressSize            = 0x73
	iosPublicAddressOffset    = 0x5F
	iosNATTypeOffset          = 0x72
	iosAddressPortOffset      = 0x11

	// Updated Vita releases read both formats. They repeat the private address
	// of a room after this marker, in the legacy format.
	vitaMarker               = "BZV1"
	vitaMarkerOffset         = 0x40
	vitaPrivateAddressOffset = 0x44
)

type addressFormat byte

const (
	addressFormatUnknown addressFormat = iota
	addressFormatLegacy                // Android and earlier Vita releases
	addressFormatIOS
	addressFormatAny // updated Vita releases
)

func (f addressFormat) String() string {
	switch f {
	case addressFormatLegacy:
		return "legacy"
	case addressFormatIOS:
		return "ios"
	case addressFormatAny:
		return "any"
	}
	return "unknown"
}

type peerAddress struct {
	ip   [4]byte
	port [2]byte
}

type hostAddress struct {
	publisher      addressFormat // what the host's own release reads
	primary        addressFormat // format of the private address at offset zero
	private        peerAddress
	privateIsKnown bool
	public         peerAddress
	natType        byte
}

func readLegacyAddress(blob []byte, offset int) peerAddress {
	var address peerAddress
	copy(address.ip[:], blob[offset:])
	copy(address.port[:], blob[offset+4:])
	return address
}

func writeLegacyAddress(blob []byte, offset int, address peerAddress) {
	copy(blob[offset:], address.ip[:])
	copy(blob[offset+4:], address.port[:])
}

func readIOSAddress(blob []byte, offset int) (peerAddress, bool) {
	var address peerAddress
	copy(address.port[:], blob[offset+iosAddressPortOffset:])
	if blob[offset] != 1 { // IPv6
		return address, false
	}
	copy(address.ip[:], blob[offset+1:])
	return address, true
}

func writeIOSAddress(blob []byte, offset int, address peerAddress) {
	copy(blob[offset:], make([]byte, iosAddressPortOffset))
	blob[offset] = 1
	copy(blob[offset+1:], address.ip[:])
	copy(blob[offset+iosAddressPortOffset:], address.port[:])
}

func parseHostAddress(blob []byte) (hostAddress, bool) {
	var host hostAddress
	switch len(blob) {
	case legacyAddressSize:
		host.publisher = addressFormatLegacy
		host.primary = addressFormatLegacy
		host.private = readLegacyAddress(blob, 0)
		host.privateIsKnown = true
		host.public = readLegacyAddress(blob, legacyPublicAddressOffset)
		host.natType = blob[legacyNATTypeOffset]
		return host, true
	case iosAddressSize:
		var ok bool
		if host.public, ok = readIOSAddress(blob, iosPublicAddressOffset); !ok {
			return hostAddress{}, false
		}
		host.natType = blob[iosNATTypeOffset]
		host.private, host.privateIsKnown = readIOSAddress(blob, 0)
		host.publisher = addressFormatIOS
		host.primary = addressFormatIOS
		if string(blob[vitaMarkerOffset:vitaMarkerOffset+len(vitaMarker)]) == vitaMarker {
			private := readLegacyAddress(blob, vitaPrivateAddressOffset)
			if !host.privateIsKnown || host.private != private {
				host.primary = addressFormatLegacy
			}
			host.publisher = addressFormatAny
			host.private = private
			host.privateIsKnown = true
		}
		return host, true
	}
	return hostAddress{}, false
}

func (h hostAddress) legacyBlob() []byte {
	blob := make([]byte, legacyAddressSize)
	writeLegacyAddress(blob, 0, h.private)
	writeLegacyAddress(blob, legacyPublicAddressOffset, h.public)
	blob[legacyNATTypeOffset] = h.natType
	return blob
}

func (h hostAddress) iosBlob() []byte {
	blob := make([]byte, iosAddressSize)
	writeIOSAddress(blob, 0, h.private)
	writeIOSAddress(blob, iosPublicAddressOffset, h.public)
	blob[iosNATTypeOffset] = h.natType
	return blob
}

// combinedBlob is readable by every release from another network, and on the
// host's network by the releases that use the primary format.
func (h hostAddress) combinedBlob(primary addressFormat) []byte {
	blob := h.iosBlob()
	if primary == addressFormatLegacy {
		copy(blob, make([]byte, iosAddressPortOffset+2))
		writeLegacyAddress(blob, 0, h.private)
	}
	writeLegacyAddress(blob, legacyPublicAddressOffset, h.public)
	blob[legacyNATTypeOffset] = h.natType
	if h.privateIsKnown {
		copy(blob[vitaMarkerOffset:], vitaMarker)
		writeLegacyAddress(blob, vitaPrivateAddressOffset, h.private)
	}
	return blob
}

// hostAddressForGuest returns the published blob itself whenever the guest is
// known to read it.
func hostAddressForGuest(blob []byte, guest, guess addressFormat) []byte {
	host, ok := parseHostAddress(blob)
	if !ok || guest == addressFormatAny || guest == host.primary {
		return blob
	}
	switch guest {
	case addressFormatLegacy:
		return host.legacyBlob()
	case addressFormatIOS:
		if !host.privateIsKnown {
			return blob
		}
		return host.iosBlob()
	}
	if guess == addressFormatUnknown {
		guess = host.primary
	}
	if host.publisher == addressFormatAny && guess == host.primary {
		return blob
	}
	if guess == addressFormatIOS && !host.privateIsKnown {
		combined := host.combinedBlob(guess)
		copy(combined[:iosAddressPortOffset+2], blob)
		return combined
	}
	return host.combinedBlob(guess)
}

func ipv4Of(value string) ([4]byte, bool) {
	var result [4]byte
	ip := net.ParseIP(value).To4()
	if ip == nil {
		return result, false
	}
	copy(result[:], ip)
	return result, true
}

func reverseIPv4(ip [4]byte) [4]byte {
	return [4]byte{ip[3], ip[2], ip[1], ip[0]}
}

// sharesNetwork reports whether a guest will use the host's private address.
func (h hostAddress) sharesNetwork(source string) bool {
	ip, ok := ipv4Of(source)
	// The blob stores addresses in little-endian order.
	return ok && h.public.ip == reverseIPv4(ip)
}

// learnAddressFormatLocked remembers which release a player uses. No release
// reports it, but the rooms that it publishes show it.
func (s *serverState) learnAddressFormatLocked(owner *identity, blob []byte) {
	host, ok := parseHostAddress(blob)
	if !ok || owner.principal == nil {
		return
	}
	owner.principal.published = &host
	if owner.principal.addressFormat == host.publisher {
		return
	}
	owner.principal.addressFormat = host.publisher
	serverLog.info("address format learned user=%016x name=%q format=%s reason=published_room",
		owner.userID, owner.name(), host.publisher)
}

// Every client uploads a report when it logs in, before its first search. It is
// a C structure followed by 12-byte entries, and the structure is larger in the
// 64-bit iOS release.
const (
	loginReportEvent      = 2
	loginReportEntrySize  = 12
	loginReportSize       = 196
	loginReportSizeIOS64  = 228
	loginReportMaxEntries = 256
)

func loginReportFormat(eventType uint32, size int) addressFormat {
	isReport := func(base int) bool {
		return size >= base && size <= base+loginReportMaxEntries*loginReportEntrySize && (size-base)%loginReportEntrySize == 0
	}
	switch {
	case eventType != loginReportEvent:
		return addressFormatUnknown
	case isReport(loginReportSizeIOS64):
		return addressFormatIOS
	case isReport(loginReportSize):
		return addressFormatLegacy
	}
	return addressFormatUnknown
}

// guessAddressFormat picks the format for a player that has not published a room
// yet. It is only a guess: a 32-bit iOS release sends the smaller report, and a
// failed join on the host's network still switches to the other format.
func (s *serverState) guessAddressFormat(player *identity, eventType uint32, size int) {
	format := loginReportFormat(eventType, size)
	if format == addressFormatUnknown || player.principal == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if player.principal.addressFormat != addressFormatUnknown || player.principal.guessedFormat == format {
		return
	}
	player.principal.guessedFormat = format
	serverLog.info("address format guessed user=%016x name=%q format=%s reason=login_report",
		player.userID, player.name(), format)
}

func (s *serverState) addressForGuestLocked(session *publishedSession, guest *identity) []byte {
	blob := session.descriptor.commonAddress
	if guest == nil || guest.principal == nil || session.owner == guest.principal {
		return blob
	}
	translated := hostAddressForGuest(blob, guest.principal.addressFormat, guest.principal.guessedFormat)
	return append([]byte(nil), translated...)
}

// retryOtherFormatLocked handles a failed join by a player whose release is
// unknown. On the host's network the private address may have been in the wrong
// format, so offer the same room once more in the other one.
func (s *serverState) retryOtherFormatLocked(session *publishedSession, userID uint64, now time.Time) bool {
	if retriedAt, retried := session.formatRetries[userID]; retried {
		// One search can report the same failure twice.
		return retriedAt.Equal(now)
	}
	registration := s.lobbyConnections[userID]
	if registration == nil || registration.identity == nil || registration.identity.principal == nil {
		return false
	}
	guest := registration.identity
	host, ok := parseHostAddress(session.descriptor.commonAddress)
	if !ok || guest.principal.addressFormat != addressFormatUnknown || !host.sharesNetwork(guest.sourceAddress()) {
		return false
	}
	tried := guest.principal.guessedFormat
	if tried == addressFormatUnknown {
		tried = host.primary
	}
	guest.principal.guessedFormat = addressFormatLegacy
	if tried == addressFormatLegacy {
		guest.principal.guessedFormat = addressFormatIOS
	}
	if session.formatRetries == nil {
		session.formatRetries = make(map[uint64]time.Time)
	}
	session.formatRetries[userID] = now
	serverLog.info("join retry with other address format joiner=%016x session=%x tried=%s next=%s",
		userID, session.sessionID, tried, guest.principal.guessedFormat)
	return true
}

var joinAnnouncementPattern = regexp.MustCompile(`(?s)^(C)(\d{1,3}(?:\.\d{1,3}){3})(:\d+#)(\d{1,3}(?:\.\d{1,3}){3})(:\d+\?.*)$`)

// correctJoinAnnouncement repairs the announcement of iOS releases that write
// their IPv4 addresses in reverse order. The address that the player connects
// from proves it.
func correctJoinAnnouncement(message []byte, source string) ([]byte, bool) {
	parts := joinAnnouncementPattern.FindSubmatch(message)
	if parts == nil {
		return message, false
	}
	sender, senderOK := ipv4Of(source)
	public, publicOK := ipv4Of(string(parts[2]))
	private, privateOK := ipv4Of(string(parts[4]))
	if !senderOK || !publicOK || !privateOK || public == sender || reverseIPv4(public) != sender {
		return message, false
	}
	// Keep an unusable address as it is: a host on the same network would
	// otherwise contact itself.
	if corrected := reverseIPv4(private); corrected[0] != 0 && corrected[0] != 127 {
		private = corrected
	}
	result := append([]byte(nil), parts[1]...)
	result = append(result, net.IP(sender[:]).String()...)
	result = append(result, parts[3]...)
	result = append(result, net.IP(private[:]).String()...)
	return append(result, parts[5]...), true
}
