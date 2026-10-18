package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"testing"
)

func testLobbyLogin(ticket []byte, field1, field2 uint32) []byte {
	if ticket == nil {
		ticket = make([]byte, 128)
	}
	w := (&bitWriter{}).bits(7, 8).bits(1, 1).bits(typeUint32, 5).bits(uint64(field1), 32).
		bits(typeUint32, 5).bits(uint64(field2), 32).raw(ticket)
	return w.bytes()
}

func testLoginRequest(userID uint64, clientValue, requestedTitleID uint32) []byte {
	return (&bitWriter{}).bits(10, 8).bits(1, 1).bits(typeUint32, 5).bits(uint64(clientValue), 32).
		bits(typeUint32, 5).bits(uint64(requestedTitleID), 32).bits(userID, 64).bytes()
}

func testCreateAccountRequest(userID uint64) []byte {
	request := testLoginRequest(userID, 0x11223344, titleID)
	request[0] = 0
	return append(request, make([]byte, 96)...)
}

func TestTigerVector(t *testing.T) {
	got := hex.EncodeToString(tiger192([]byte("abc")))
	want := "2aab1484e8c158f2bfb8c5ff41b57a525129131c957b5f93"
	if got != want {
		t.Fatalf("Tiger-192 mismatch: got %s, want %s", got, want)
	}
}

func TestLoginRequestBitLayout(t *testing.T) {
	payload, err := hex.DecodeString("0a11d18c480422400200786f5e4d3c2b1a0900")
	if err != nil {
		t.Fatal(err)
	}
	request, err := parseLoginAuthRequest(payload)
	if err != nil {
		t.Fatal(err)
	}
	if request.clientValue != 0x11223344 || request.titleID != titleID || request.userID != 0x0123456789ABCDEF {
		t.Fatalf("unexpected login request: %+v", request)
	}
	create, err := parseAuthRequest(testCreateAccountRequest(0))
	if err != nil {
		t.Fatal(err)
	}
	if create.requestType != 0 || create.clientValue != 0x11223344 || create.titleID != titleID || create.userID != 0 {
		t.Fatalf("unexpected account request: %+v", create)
	}
}

func TestLobbyHMACRejectsWrongSession(t *testing.T) {
	key := make([]byte, 24)
	for index := range key {
		key[index] = byte(index)
	}
	frame, err := encryptLobbyRequest([]byte{0x15, 0x03, 0x05}, key, 9)
	if err != nil {
		t.Fatal(err)
	}
	counter, _, err := decryptLobbyFrame(frame[4:], key)
	if err != nil || counter != 9 {
		t.Fatalf("valid frame failed: counter=%d err=%v", counter, err)
	}
	wrong := make([]byte, 24)
	for index := range wrong {
		wrong[index] = byte(index + 1)
	}
	if _, _, err := decryptLobbyFrame(frame[4:], wrong); err == nil {
		t.Fatal("wrong session key was accepted")
	}
}

func TestLobbyLoginBitLayout(t *testing.T) {
	ticket := make([]byte, 128)
	for index := range ticket {
		ticket[index] = byte(index)
	}
	payload := testLobbyLogin(ticket, 0x11223344, 0x55667788)
	if len(payload) != lobbyLoginPayloadSize {
		t.Fatalf("got %d bytes, want %d", len(payload), lobbyLoginPayloadSize)
	}
	parsed, err := parseLobbyLogin(payload)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(parsed, ticket) {
		t.Fatal("lobby ticket changed during parsing")
	}
}

func TestAuthTicketLayout(t *testing.T) {
	key := make([]byte, 24)
	for index := range key {
		key[index] = byte(index)
	}
	ticket, err := buildAuthTicket(key, 0x0123456789ABCDEF, "TestPlayer", 100, 200)
	if err != nil {
		t.Fatal(err)
	}
	if len(ticket) != 128 || binary.LittleEndian.Uint32(ticket[:4]) != authTicketMagic || binary.LittleEndian.Uint32(ticket[5:9]) != titleID {
		t.Fatalf("invalid ticket header: %x", ticket[:17])
	}
	if binary.LittleEndian.Uint64(ticket[17:25]) != 0x0123456789ABCDEF || binary.LittleEndian.Uint64(ticket[25:33]) != 0x0123456789ABCDEF {
		t.Fatal("ticket user IDs are incorrect")
	}
	if !bytes.Equal(ticket[97:121], key) || !bytes.Equal(ticket[121:124], []byte{0x55, 0x33, 0x22}) {
		t.Fatal("ticket session material is incorrect")
	}
	parsed, err := parseAuthTicket(ticket)
	if err != nil {
		t.Fatal(err)
	}
	if parsed.userID != 0x0123456789ABCDEF || parsed.username != "TestPlayer" || !bytes.Equal(parsed.sessionKey, key) {
		t.Fatalf("parsed ticket=%+v", parsed)
	}
	broken := append([]byte(nil), ticket...)
	broken[0] ^= 0xff
	if _, err := parseAuthTicket(broken); err == nil {
		t.Fatal("invalid auth ticket magic was accepted")
	}
	broken = append([]byte(nil), ticket...)
	broken[121] ^= 0xff
	if _, err := parseAuthTicket(broken); err == nil {
		t.Fatal("invalid auth ticket session marker was accepted")
	}
}

func TestByteCodecRoundTrip(t *testing.T) {
	w := (&byteWriter{}).uint8(9).int32(-7).uint32(0x11223344).uint64(0x0123456789ABCDEF).
		string("value").blob([]byte{1, 2, 3})
	r := newByteReader(w.bytes())
	u8, err := r.uint8()
	if err != nil || u8 != 9 {
		t.Fatalf("uint8: %d %v", u8, err)
	}
	i32, err := r.int32()
	if err != nil || i32 != -7 {
		t.Fatalf("int32: %d %v", i32, err)
	}
	u32, err := r.uint32()
	if err != nil || u32 != 0x11223344 {
		t.Fatalf("uint32: %x %v", u32, err)
	}
	u64, err := r.uint64()
	if err != nil || u64 != 0x0123456789ABCDEF {
		t.Fatalf("uint64: %x %v", u64, err)
	}
	text, err := r.string()
	if err != nil || text != "value" {
		t.Fatalf("string: %q %v", text, err)
	}
	blob, err := r.blob()
	if err != nil || !bytes.Equal(blob, []byte{1, 2, 3}) || r.remaining() != 0 {
		t.Fatalf("blob: %x remaining=%d err=%v", blob, r.remaining(), err)
	}
}

func TestReadMatchmakingFindCriteriaWithVitaMapFields(t *testing.T) {
	payload, err := hex.DecodeString("080100000008000000000832000000085689997c07010000000001010101010101")
	if err != nil {
		t.Fatal(err)
	}
	criteria, err := readMatchmakingFindCriteria(newByteReader(payload))
	if err != nil {
		t.Fatal(err)
	}
	if !criteria.hasLimit || criteria.limit != 50 || !criteria.hasMapHash || criteria.mapHash != 0x7c998956 || !criteria.hasMode || criteria.mode != 1 {
		t.Fatalf("criteria=%+v", criteria)
	}
}

func TestMatchmakingDescriptorReportedFullRoster(t *testing.T) {
	if (matchmakingDescriptor{baseB: 4, gameB: 3}).hasReportedFullRoster() {
		t.Fatal("three players filled a four-player room")
	}
	if !(matchmakingDescriptor{baseB: 4, gameB: 4}).hasReportedFullRoster() {
		t.Fatal("four players did not fill a four-player room")
	}
	if (matchmakingDescriptor{baseB: 0, gameB: 4}).hasReportedFullRoster() {
		t.Fatal("unknown capacity was treated as a full roster")
	}
	if slots := (matchmakingDescriptor{baseB: 4, gameB: 3}).availableSlots(); slots != 1 {
		t.Fatalf("available slots=%d", slots)
	}
}

func TestMatchmakingDescriptorDecodesNativeInProgressState(t *testing.T) {
	waiting := matchmakingDescriptor{gameE: 1}
	inProgress := matchmakingDescriptor{gameE: 17}
	if waiting.mode() != 1 || waiting.inProgress() {
		t.Fatalf("waiting descriptor decoded as mode=%d inProgress=%t", waiting.mode(), waiting.inProgress())
	}
	if inProgress.mode() != 1 || !inProgress.inProgress() {
		t.Fatalf("active descriptor decoded as mode=%d inProgress=%t", inProgress.mode(), inProgress.inProgress())
	}
}
