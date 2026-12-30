package main

import (
	"bytes"
	"crypto/cipher"
	"crypto/des"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha1"
	"crypto/subtle"
	"encoding/binary"
	"errors"
	"fmt"
	"math"
	"strings"
	"time"

	"github.com/cxmcc/tiger"
)

const (
	authTicketMagic             = 0xEFBDADDE
	authStatusOK                = 700
	titleID                     = 18436
	matchmakingService          = 21
	matchmakingCreate           = 1
	matchmakingUpdate           = 2
	matchmakingDelete           = 3
	matchmakingFind             = 5
	messagingService            = 6
	messagingSendGlobal         = 14
	titleUtilitiesService       = 12
	titleUtilitiesGetServerTime = 6
	eventLogService             = 67
	eventLogRecordBin           = 2
	lobbyProtocolVersion        = 200
	lobbyMessageLimit           = 0xFFFF
	lobbyLoginMessage           = 7
	lobbyLoginPayloadSize       = 139
	typeUint8                   = 3
	typeInt32                   = 7
	typeUint32                  = 8
	typeUint64                  = 10
	typeString                  = 16
	typeBlob                    = 19
)

var errProtocol = errors.New("protocol error")

func protocolError(format string, args ...interface{}) error {
	return fmt.Errorf("%w: %s", errProtocol, fmt.Sprintf(format, args...))
}

type bitReader struct {
	data   []byte
	offset int
}

func newBitReader(data []byte) *bitReader {
	return &bitReader{data: data}
}

func (r *bitReader) remaining() int {
	return len(r.data)*8 - r.offset
}

func (r *bitReader) bits(count int) (uint64, error) {
	if count < 0 || count > 64 || count > r.remaining() {
		return 0, protocolError("truncated bit buffer")
	}
	var value uint64
	for index := 0; index < count; index++ {
		value |= uint64((r.data[r.offset>>3]>>(r.offset&7))&1) << index
		r.offset++
	}
	return value, nil
}

type bitWriter struct {
	data   []byte
	offset int
}

func (w *bitWriter) bits(value uint64, count int) *bitWriter {
	for index := 0; index < count; index++ {
		byteOffset := w.offset >> 3
		if byteOffset == len(w.data) {
			w.data = append(w.data, 0)
		}
		w.data[byteOffset] |= byte((value>>index)&1) << (w.offset & 7)
		w.offset++
	}
	return w
}

func (w *bitWriter) raw(value []byte) *bitWriter {
	for _, b := range value {
		w.bits(uint64(b), 8)
	}
	return w
}

func (w *bitWriter) bytes() []byte {
	return append([]byte(nil), w.data...)
}

type authRequest struct {
	requestType byte
	clientValue uint32
	titleID     uint32
	userID      uint64
}

func readBits(r *bitReader, count int) (uint64, error) {
	return r.bits(count)
}

func expectBits(r *bitReader, count int, expected uint64, message string) error {
	value, err := r.bits(count)
	if err != nil {
		return err
	}
	if value != expected {
		return protocolError(message)
	}
	return nil
}

func parseAuthRequest(payload []byte) (authRequest, error) {
	r := newBitReader(payload)
	requestType, err := readBits(r, 8)
	if err != nil {
		return authRequest{}, err
	}
	if requestType != 0 && requestType != 10 {
		return authRequest{}, protocolError("unsupported auth request type")
	}
	if err := expectBits(r, 1, 1, "unsupported auth request encoding"); err != nil {
		return authRequest{}, err
	}
	if err := expectBits(r, 5, typeUint32, "auth client value is not uint32"); err != nil {
		return authRequest{}, err
	}
	clientValue, err := readBits(r, 32)
	if err != nil {
		return authRequest{}, err
	}
	if err := expectBits(r, 5, typeUint32, "auth title ID is not uint32"); err != nil {
		return authRequest{}, err
	}
	requestTitleID, err := readBits(r, 32)
	if err != nil {
		return authRequest{}, err
	}
	userID, err := readBits(r, 64)
	if err != nil {
		return authRequest{}, err
	}
	return authRequest{byte(requestType), uint32(clientValue), uint32(requestTitleID), userID}, nil
}

func parseLoginAuthRequest(payload []byte) (authRequest, error) {
	request, err := parseAuthRequest(payload)
	if err != nil {
		return authRequest{}, err
	}
	if request.requestType != 10 {
		return authRequest{}, protocolError("not a login auth request")
	}
	return request, nil
}

type byteReader struct {
	data   []byte
	offset int
}

func newByteReader(data []byte) *byteReader {
	return &byteReader{data: data}
}

func (r *byteReader) remaining() int {
	return len(r.data) - r.offset
}

func (r *byteReader) raw(size int) ([]byte, error) {
	if size < 0 || size > r.remaining() {
		return nil, protocolError("truncated byte buffer")
	}
	value := r.data[r.offset : r.offset+size]
	r.offset += size
	return value, nil
}

func (r *byteReader) expectType(expected byte) error {
	value, err := r.raw(1)
	if err != nil {
		return err
	}
	if value[0] != expected {
		return protocolError("expected type %d, got %d", expected, value[0])
	}
	return nil
}

func (r *byteReader) uint8() (byte, error) {
	if err := r.expectType(typeUint8); err != nil {
		return 0, err
	}
	value, err := r.raw(1)
	if err != nil {
		return 0, err
	}
	return value[0], nil
}

func (r *byteReader) int32() (int32, error) {
	if err := r.expectType(typeInt32); err != nil {
		return 0, err
	}
	value, err := r.raw(4)
	if err != nil {
		return 0, err
	}
	return int32(binary.LittleEndian.Uint32(value)), nil
}

func (r *byteReader) uint32() (uint32, error) {
	if err := r.expectType(typeUint32); err != nil {
		return 0, err
	}
	value, err := r.raw(4)
	if err != nil {
		return 0, err
	}
	return binary.LittleEndian.Uint32(value), nil
}

func (r *byteReader) uint64() (uint64, error) {
	if err := r.expectType(typeUint64); err != nil {
		return 0, err
	}
	value, err := r.raw(8)
	if err != nil {
		return 0, err
	}
	return binary.LittleEndian.Uint64(value), nil
}

func (r *byteReader) string() (string, error) {
	if err := r.expectType(typeString); err != nil {
		return "", err
	}
	end := -1
	for index, value := range r.data[r.offset:] {
		if value == 0 {
			end = index
			break
		}
	}
	if end < 0 {
		return "", protocolError("unterminated string")
	}
	value, err := r.raw(end + 1)
	if err != nil {
		return "", err
	}
	return strings.ToValidUTF8(string(value[:len(value)-1]), "\uFFFD"), nil
}

func (r *byteReader) blob() ([]byte, error) {
	if err := r.expectType(typeBlob); err != nil {
		return nil, err
	}
	size, err := r.uint32()
	if err != nil {
		return nil, err
	}
	if uint64(size) > uint64(r.remaining()) {
		return nil, protocolError("truncated byte buffer")
	}
	value, err := r.raw(int(size))
	if err != nil {
		return nil, err
	}
	return append([]byte(nil), value...), nil
}

type byteWriter struct {
	data []byte
}

func (w *byteWriter) raw(value []byte) *byteWriter {
	w.data = append(w.data, value...)
	return w
}

func (w *byteWriter) uint8(value byte) *byteWriter {
	w.data = append(w.data, typeUint8, value)
	return w
}

func (w *byteWriter) int32(value int32) *byteWriter {
	w.data = append(w.data, typeInt32)
	var encoded [4]byte
	binary.LittleEndian.PutUint32(encoded[:], uint32(value))
	w.data = append(w.data, encoded[:]...)
	return w
}

func (w *byteWriter) uint32(value uint32) *byteWriter {
	w.data = append(w.data, typeUint32)
	var encoded [4]byte
	binary.LittleEndian.PutUint32(encoded[:], value)
	w.data = append(w.data, encoded[:]...)
	return w
}

func (w *byteWriter) uint64(value uint64) *byteWriter {
	w.data = append(w.data, typeUint64)
	var encoded [8]byte
	binary.LittleEndian.PutUint64(encoded[:], value)
	w.data = append(w.data, encoded[:]...)
	return w
}

func (w *byteWriter) string(value string) *byteWriter {
	w.data = append(w.data, typeString)
	w.data = append(w.data, []byte(value)...)
	w.data = append(w.data, 0)
	return w
}

func (w *byteWriter) blob(value []byte) *byteWriter {
	w.data = append(w.data, typeBlob)
	w.uint32(uint32(len(value)))
	w.data = append(w.data, value...)
	return w
}

func (w *byteWriter) bytes() []byte {
	return append([]byte(nil), w.data...)
}

type matchmakingDescriptor struct {
	commonAddress []byte
	baseA         uint32
	baseB         uint32
	gameA         uint32
	gameB         uint32
	playerID      uint64
	playerName    string
	gameC         uint32
	gameD         uint32
	gameE         int32
}

const (
	matchmakingModeMask       int32 = 0x0f
	matchmakingInProgressFlag int32 = 0x10
	// The map-vote flow passes HashString_Djb2Lowercase("") as its query.
	matchmakingAnyMapHash   uint32 = 5381
	matchmakingVoteRoomHash uint32 = 0xe7f7ff9f
)

// Map hashes are HashString_Djb2Lowercase of the game's own map names.
var mapNames = map[uint32]string{
	0x7c998956:              "Kino",
	0xef3be7a8:              "Ascension",
	0x0ffc6b53:              "Nacht",
	0x220c2a65:              "Call of the Dead",
	0x082c6625:              "Dead Ops",
	0x102a2359:              "Proto",
	0x365abbd8:              "Der Riese",
	matchmakingVoteRoomHash: "map vote",
	matchmakingAnyMapHash:   "any",
}

// mapName formats a map hash for the log, with its name when it is known.
func mapName(hash uint32) string {
	if name, known := mapNames[hash]; known {
		return fmt.Sprintf("%08x(%s)", hash, name)
	}
	return fmt.Sprintf("%08x", hash)
}

func (d matchmakingDescriptor) maxPlayers() int {
	if d.baseB < 2 || d.baseB > 4 {
		return 4
	}
	return int(d.baseB)
}

func (d matchmakingDescriptor) reportedPlayers() int {
	maxPlayers := d.maxPlayers()
	if d.gameB == 0 {
		return 1
	}
	if d.gameB >= uint32(maxPlayers) {
		return maxPlayers
	}
	return int(d.gameB)
}

func (d matchmakingDescriptor) availableSlots() int {
	return d.maxPlayers() - d.reportedPlayers()
}

func (d matchmakingDescriptor) mode() int32 {
	return d.gameE & matchmakingModeMask
}

func (d matchmakingDescriptor) inProgress() bool {
	return d.gameE&matchmakingInProgressFlag != 0
}

func (d matchmakingDescriptor) hasReportedFullRoster() bool {
	// The native create command sets baseB to 4 and gameB to 1; room updates
	// replace gameB with the three-bit roster count.
	return d.baseB >= 2 && d.baseB <= 4 && d.gameB >= d.baseB
}

func (d matchmakingDescriptor) concreteMapHash() (uint32, bool) {
	for _, value := range [...]uint32{d.gameA, d.gameD} {
		if value != 0 && value != matchmakingAnyMapHash && value != matchmakingVoteRoomHash {
			return value, true
		}
	}
	return 0, false
}

func readMatchmakingDescriptor(r *byteReader) (matchmakingDescriptor, error) {
	var descriptor matchmakingDescriptor
	var err error
	if descriptor.commonAddress, err = r.blob(); err != nil {
		return descriptor, err
	}
	if descriptor.baseA, err = r.uint32(); err != nil {
		return descriptor, err
	}
	if descriptor.baseB, err = r.uint32(); err != nil {
		return descriptor, err
	}
	if descriptor.gameA, err = r.uint32(); err != nil {
		return descriptor, err
	}
	if descriptor.gameB, err = r.uint32(); err != nil {
		return descriptor, err
	}
	if descriptor.playerID, err = r.uint64(); err != nil {
		return descriptor, err
	}
	if descriptor.playerName, err = r.string(); err != nil {
		return descriptor, err
	}
	if descriptor.gameC, err = r.uint32(); err != nil {
		return descriptor, err
	}
	if descriptor.gameD, err = r.uint32(); err != nil {
		return descriptor, err
	}
	if descriptor.gameE, err = r.int32(); err != nil {
		return descriptor, err
	}
	return descriptor, nil
}

func (d matchmakingDescriptor) writePublish(w *byteWriter) *byteWriter {
	return w.blob(d.commonAddress).uint32(d.baseA).uint32(d.baseB).uint32(d.gameA).uint32(d.gameB).
		uint64(d.playerID).string(d.playerName).uint32(d.gameC).uint32(d.gameD).int32(d.gameE)
}

func (d matchmakingDescriptor) writeSearchResult(w *byteWriter, sessionID []byte, serverField uint32) *byteWriter {
	w.blob(d.commonAddress).blob(sessionID).uint32(d.baseA).uint32(d.baseB).uint32(serverField)
	return w.uint32(d.gameA).uint32(d.gameB).uint64(d.playerID).string(d.playerName).
		uint32(d.gameC).uint32(d.gameD).int32(d.gameE)
}

func tiger192(data []byte) []byte {
	hash := tiger.New()
	_, _ = hash.Write(data)
	return hash.Sum(nil)
}

func lobbyIV(packetCounter uint32) []byte {
	var counter [4]byte
	binary.LittleEndian.PutUint32(counter[:], packetCounter)
	return tiger192(counter[:])[:8]
}

func tripleDESDecrypter(key, iv []byte) (cipher.BlockMode, error) {
	block, err := des.NewTripleDESCipher(key)
	if err != nil {
		return nil, err
	}
	return cipher.NewCBCDecrypter(block, iv), nil
}

func decryptLobbyFrame(body, sessionKey []byte) (uint32, []byte, error) {
	if len(body) < 13 || body[0] != 1 {
		return 0, nil, protocolError("not an encrypted lobby frame")
	}
	packetCounter := binary.LittleEndian.Uint32(body[1:5])
	ciphertext := body[5:]
	if len(ciphertext)%des.BlockSize != 0 {
		return 0, nil, protocolError("misaligned lobby ciphertext")
	}
	mode, err := tripleDESDecrypter(sessionKey, lobbyIV(packetCounter))
	if err != nil {
		return 0, nil, err
	}
	plaintext := make([]byte, len(ciphertext))
	mode.CryptBlocks(plaintext, ciphertext)
	if len(plaintext) < 6 {
		return 0, nil, protocolError("short lobby plaintext")
	}
	mac := hmac.New(sha1.New, sessionKey)
	_, _ = mac.Write(plaintext[5:])
	expected := mac.Sum(nil)[:4]
	if subtle.ConstantTimeCompare(plaintext[:4], expected) != 1 {
		return 0, nil, protocolError("invalid lobby HMAC")
	}
	return packetCounter, plaintext, nil
}

func encryptLobbyRequest(payload, sessionKey []byte, packetCounter uint32) ([]byte, error) {
	plaintext := make([]byte, 4, 4+len(payload)+7)
	plaintext = append(plaintext, payload...)
	paddedSize := (len(plaintext) + 7) &^ 7
	for len(plaintext) < paddedSize {
		plaintext = append(plaintext, byte(packetCounter))
	}
	mac := hmac.New(sha1.New, sessionKey)
	_, _ = mac.Write(plaintext[5:])
	copy(plaintext[:4], mac.Sum(nil)[:4])
	block, err := des.NewTripleDESCipher(sessionKey)
	if err != nil {
		return nil, err
	}
	ciphertext := make([]byte, len(plaintext))
	cipher.NewCBCEncrypter(block, lobbyIV(packetCounter)).CryptBlocks(ciphertext, plaintext)
	body := make([]byte, 5, 5+len(ciphertext))
	body[0] = 1
	binary.LittleEndian.PutUint32(body[1:5], packetCounter)
	body = append(body, ciphertext...)
	return frame(body), nil
}

func frame(body []byte) []byte {
	result := make([]byte, 4, 4+len(body))
	binary.LittleEndian.PutUint32(result, uint32(len(body)))
	return append(result, body...)
}

func plainFrame(payload []byte) []byte {
	body := make([]byte, 1, 1+len(payload))
	body[0] = 0
	body = append(body, payload...)
	return frame(body)
}

func authReply(replyType byte, status, seed uint32, ticket []byte) ([]byte, error) {
	if len(ticket) != 128 {
		return nil, fmt.Errorf("auth ticket must be 128 bytes")
	}
	payload := (&bitWriter{}).bits(1, 1).bits(typeUint32, 5).bits(uint64(status), 32).
		bits(typeUint32, 5).bits(uint64(seed), 32).raw(ticket).bytes()
	return plainFrame(append([]byte{replyType}, payload...)), nil
}

func lobbyConnectPreamble(messageLimit uint32) []byte {
	result := make([]byte, 8)
	binary.LittleEndian.PutUint32(result[0:4], lobbyProtocolVersion)
	binary.LittleEndian.PutUint32(result[4:8], messageLimit)
	return result
}

func parseLobbyLogin(payload []byte) ([]byte, error) {
	if len(payload) != lobbyLoginPayloadSize {
		return nil, protocolError("invalid lobby login size %d", len(payload))
	}
	r := newBitReader(payload)
	if err := expectBits(r, 8, lobbyLoginMessage, "invalid lobby login message"); err != nil {
		return nil, err
	}
	if err := expectBits(r, 1, 1, "unsupported lobby login encoding"); err != nil {
		return nil, err
	}
	if err := expectBits(r, 5, typeUint32, "lobby login field 1 is not uint32"); err != nil {
		return nil, err
	}
	if _, err := r.bits(32); err != nil {
		return nil, err
	}
	if err := expectBits(r, 5, typeUint32, "lobby login field 2 is not uint32"); err != nil {
		return nil, err
	}
	if _, err := r.bits(32); err != nil {
		return nil, err
	}
	ticket := make([]byte, 128)
	for index := range ticket {
		value, err := r.bits(8)
		if err != nil {
			return nil, err
		}
		ticket[index] = byte(value)
	}
	padding, err := r.bits(r.remaining())
	if err != nil {
		return nil, err
	}
	if padding != 0 {
		return nil, protocolError("nonzero lobby login padding")
	}
	return ticket, nil
}

type parsedAuthTicket struct {
	userID     uint64
	username   string
	sessionKey []byte
}

func parseAuthTicket(ticket []byte) (parsedAuthTicket, error) {
	if len(ticket) != 128 {
		return parsedAuthTicket{}, protocolError("invalid auth ticket size %d", len(ticket))
	}
	if binary.LittleEndian.Uint32(ticket[0:4]) != authTicketMagic {
		return parsedAuthTicket{}, protocolError("invalid auth ticket magic")
	}
	if binary.LittleEndian.Uint32(ticket[5:9]) != titleID {
		return parsedAuthTicket{}, protocolError("invalid auth ticket title ID")
	}
	userID := binary.LittleEndian.Uint64(ticket[17:25])
	if userID == 0 || binary.LittleEndian.Uint64(ticket[25:33]) != userID {
		return parsedAuthTicket{}, protocolError("invalid auth ticket user IDs")
	}
	nameBytes := ticket[33:97]
	if end := bytes.IndexByte(nameBytes, 0); end >= 0 {
		nameBytes = nameBytes[:end]
	}
	if len(nameBytes) == 0 {
		return parsedAuthTicket{}, protocolError("empty auth ticket username")
	}
	sessionKey := append([]byte(nil), ticket[97:121]...)
	if bytes.Equal(sessionKey, make([]byte, len(sessionKey))) {
		return parsedAuthTicket{}, protocolError("empty auth ticket session key")
	}
	if !bytes.Equal(ticket[121:124], []byte{0x55, 0x33, 0x22}) {
		return parsedAuthTicket{}, protocolError("invalid auth ticket session marker")
	}
	return parsedAuthTicket{userID: userID, username: string(nameBytes), sessionKey: sessionKey}, nil
}

func buildAuthTicket(sessionKey []byte, userID uint64, username string, issued, expires uint32) ([]byte, error) {
	if len(sessionKey) != 24 {
		return nil, fmt.Errorf("session key must be 24 bytes")
	}
	ticket := make([]byte, 128)
	binary.LittleEndian.PutUint32(ticket[0:4], authTicketMagic)
	binary.LittleEndian.PutUint32(ticket[5:9], titleID)
	binary.LittleEndian.PutUint32(ticket[9:13], issued)
	binary.LittleEndian.PutUint32(ticket[13:17], expires)
	binary.LittleEndian.PutUint64(ticket[17:25], userID)
	binary.LittleEndian.PutUint64(ticket[25:33], userID)
	name := []byte(username)
	if len(name) > 63 {
		name = name[:63]
	}
	copy(ticket[33:97], name)
	copy(ticket[97:121], sessionKey)
	copy(ticket[121:124], []byte{0x55, 0x33, 0x22})
	return ticket, nil
}

func looksLikeLobbyTask(plaintext []byte) bool {
	return len(plaintext) >= 7 && plaintext[4] > 0 && plaintext[4] < 128 && plaintext[5] == typeUint8 && plaintext[6] < 128
}

func taskReply(transactionID uint64, results [][]byte, totalResults *uint32, status uint32) []byte {
	w := (&byteWriter{}).uint64(transactionID).uint32(status)
	if status != 0 {
		return plainFrame(append([]byte{1}, w.bytes()...))
	}
	w.uint8(1).uint32(uint32(len(results)))
	if len(results) != 0 {
		total := uint32(len(results))
		if totalResults != nil {
			total = *totalResults
		}
		w.uint32(total)
		for _, result := range results {
			w.raw(result)
		}
	}
	return plainFrame(append([]byte{1}, w.bytes()...))
}

func globalInstantMessage(senderID uint64, senderName string, recipientID uint64, message []byte) []byte {
	payload := (&byteWriter{}).uint32(7).uint64(senderID).string(senderName).uint64(recipientID).blob(message).bytes()
	return plainFrame(append([]byte{2}, payload...))
}

func randomBytes(size int) ([]byte, error) {
	value := make([]byte, size)
	if _, err := rand.Read(value); err != nil {
		return nil, err
	}
	return value, nil
}

func unixTime32() uint32 {
	now := time.Now().Unix()
	if now < 0 {
		return 0
	}
	if now > math.MaxUint32 {
		return math.MaxUint32
	}
	return uint32(now)
}
