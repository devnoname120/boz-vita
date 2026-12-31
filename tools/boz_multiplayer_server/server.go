package main

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"net"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	maxTCPFrameSize   = 1024 * 1024
	lobbyWriteTimeout = 10 * time.Second
	lobbyReadTimeout  = 150 * time.Second
	// The native OnlineJoiningTimeout is 10 seconds. Keep a small margin for
	// the final peer retry and host roster update.
	joinAttemptTTL          = 15 * time.Second
	failedJoinCooldown      = 15 * time.Second
	unreachableJoinFailures = 4
	// Rooms of a host that this many players recently failed to join are
	// offered after all others.
	unreliableHostFailures = 2
	unreliableHostTTL      = 30 * time.Minute
	activeRepublishWindow  = 90 * time.Second
)

type principal struct {
	userID        uint64
	client        clientVersion  // from the login report; guarded by serverState.mu
	platform      clientPlatform // also known for some releases without a version, for display; guarded by serverState.mu
	reported      bool           // sent a login report; guarded by serverState.mu
	addressFormat addressFormat  // learned; guarded by serverState.mu
	guessedFormat addressFormat  // from the login report or a failed join; guarded by serverState.mu
	// Players that recently failed to join any room of this host. Hosts often
	// reopen their room, so this outlives a session. Guarded by serverState.mu.
	failedGuests map[uint64]time.Time
	// Addresses of the last room; guarded by serverState.mu.
	published *hostAddress
	// For the public status and "Reconnect"; guarded by serverState.mu.
	status playerStatus
}

// isUnreliable reports whether several players recently failed to join this
// host, for example because of its NAT.
func (p *principal) isUnreliable(now time.Time) bool {
	if p == nil {
		return false
	}
	failures := 0
	for userID, failedAt := range p.failedGuests {
		if now.Sub(failedAt) > unreliableHostTTL {
			delete(p.failedGuests, userID)
			continue
		}
		failures++
	}
	return failures >= unreliableHostFailures
}

type identity struct {
	userID     uint64
	principal  *principal
	sessionKey []byte
	source     string
	mu         sync.RWMutex
	username   string
}

func (i *identity) name() string {
	i.mu.RLock()
	defer i.mu.RUnlock()
	return i.username
}

func (i *identity) setName(value string) {
	i.mu.Lock()
	i.username = value
	i.mu.Unlock()
}

func (i *identity) sourceAddress() string {
	i.mu.RLock()
	defer i.mu.RUnlock()
	return i.source
}

func (i *identity) setSourceAddress(value string) {
	i.mu.Lock()
	i.source = value
	i.mu.Unlock()
}

type publishedSession struct {
	sessionID          []byte
	owner              *principal
	label              uint32 // map hash as the host published it
	descriptor         matchmakingDescriptor
	failedJoiners      map[uint64]struct{}
	joinCooldowns      map[uint64]time.Time
	announcedJoiners   map[uint64]time.Time
	formatRetries      map[uint64]time.Time
	inferredInProgress bool
	publishedAt        time.Time
}

type deletedSession struct {
	descriptor       matchmakingDescriptor
	deletedAt        time.Time
	searchedAfter    bool
	announcedJoiners map[uint64]time.Time
}

type matchmakingOffer struct {
	sessionID string
	offeredAt time.Time
}

type matchmakingFindCriteria struct {
	limit      int
	hasLimit   bool
	mapHash    uint32
	hasMapHash bool
	reconnect  bool
	mode       int32
	hasMode    bool
}

func formatReasonCounts(counts map[string]int) string {
	if len(counts) == 0 {
		return "none"
	}
	keys := make([]string, 0, len(counts))
	for reason := range counts {
		keys = append(keys, reason)
	}
	sort.Strings(keys)
	values := make([]string, 0, len(keys))
	for _, reason := range keys {
		values = append(values, fmt.Sprintf("%s:%d", reason, counts[reason]))
	}
	return strings.Join(values, ",")
}

type lobbyRegistration struct {
	identity   *identity
	connection *lobbyConnection
}

type lobbyConnection struct {
	conn        net.Conn
	address     net.Addr
	connectedAt time.Time
	mu          sync.Mutex
	sendCount   uint64
	closed      bool
	closeReason error
}

func (c *lobbyConnection) send(frame []byte) error {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.closed {
		if c.closeReason != nil {
			return c.closeReason
		}
		return net.ErrClosed
	}
	c.sendCount++
	head := frame
	if len(head) > 96 {
		head = head[:96]
	}
	serverLog.debugf("tcp %s outbound count=%d size=%d head=%x", c.address, c.sendCount, len(frame), head)
	if err := writeAllWithTimeout(c.conn, frame, lobbyWriteTimeout); err != nil {
		c.closed = true
		c.closeReason = err
		return err
	}
	return nil
}

func (c *lobbyConnection) close(reason error) {
	_ = c.conn.Close()
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.closed {
		return
	}
	c.closed = true
	c.closeReason = reason
}

type serverState struct {
	mu                sync.RWMutex
	identities        []*identity
	sessions          map[string]*publishedSession
	sessionOrder      []string
	joinAttempts      map[string]map[uint64]time.Time
	matchmakingOffers map[uint64]matchmakingOffer
	deletedSessions   map[*principal]*deletedSession
	lobbyConnections  map[uint64]*lobbyRegistration
	nextUserID        uint64
	nextConnectionID  uint64
	nextSessionID     uint64
	nextTransactionID uint64
	stunBindings      map[string][]stunBinding
	fixtureClones     int
	fixturePeer       *fixturePeer
	fixtureUserID     uint64
	now               func() time.Time
}

func newServerState(fixtureClones int, fixture *fixturePeer) *serverState {
	return &serverState{
		sessions:          make(map[string]*publishedSession),
		joinAttempts:      make(map[string]map[uint64]time.Time),
		matchmakingOffers: make(map[uint64]matchmakingOffer),
		deletedSessions:   make(map[*principal]*deletedSession),
		lobbyConnections:  make(map[uint64]*lobbyRegistration),
		stunBindings:      make(map[string][]stunBinding),
		nextUserID:        1,
		nextConnectionID:  1,
		nextSessionID:     1,
		nextTransactionID: 1,
		fixtureClones:     fixtureClones,
		fixturePeer:       fixture,
		fixtureUserID:     0xF17E000000000001,
		now:               time.Now,
	}
}

func cloneDescriptor(descriptor matchmakingDescriptor) matchmakingDescriptor {
	descriptor.commonAddress = append([]byte(nil), descriptor.commonAddress...)
	return descriptor
}

func cloneJoiners(joiners map[uint64]time.Time) map[uint64]time.Time {
	if len(joiners) == 0 {
		return nil
	}
	result := make(map[uint64]time.Time, len(joiners))
	for userID, joinedAt := range joiners {
		result[userID] = joinedAt
	}
	return result
}

func cloneRecentJoiners(joiners map[uint64]time.Time, cutoff time.Time) map[uint64]time.Time {
	if len(joiners) == 0 {
		return nil
	}
	result := make(map[uint64]time.Time, len(joiners))
	for userID, joinedAt := range joiners {
		if joinedAt.After(cutoff) {
			result[userID] = joinedAt
		}
	}
	if len(result) == 0 {
		return nil
	}
	return result
}

func (s *serverState) createIdentity(requestedUserID uint64) (*identity, error) {
	return s.createIdentityForSource(requestedUserID, "")
}

func (s *serverState) createIdentityForSource(requestedUserID uint64, source string) (*identity, error) {
	sessionKey, err := randomBytes(24)
	if err != nil {
		return nil, err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	playerIndex := s.nextUserID
	s.nextUserID++
	username := fmt.Sprintf("LocalPlayer%d", playerIndex)
	userID := requestedUserID
	if userID == 0 {
		hash := tiger192([]byte(strings.ToLower(username)))
		userID = binary.LittleEndian.Uint64(hash[:8])
	}
	owner := s.principalForUserIDLocked(userID)
	if owner == nil {
		owner = &principal{userID: userID}
	}
	value := &identity{userID: userID, principal: owner, username: username, sessionKey: sessionKey, source: source}
	s.identities = append(s.identities, value)
	return value, nil
}

func (s *serverState) restoreIdentityFromTicket(ticket parsedAuthTicket, source string) *identity {
	s.mu.Lock()
	defer s.mu.Unlock()
	for index := len(s.identities) - 1; index >= 0; index-- {
		candidate := s.identities[index]
		if candidate.userID == ticket.userID && bytes.Equal(candidate.sessionKey, ticket.sessionKey) {
			candidate.setSourceAddress(source)
			return candidate
		}
	}
	owner := s.principalForUserIDLocked(ticket.userID)
	if owner == nil {
		owner = &principal{userID: ticket.userID}
	}
	value := &identity{
		userID:     ticket.userID,
		principal:  owner,
		username:   ticket.username,
		sessionKey: append([]byte(nil), ticket.sessionKey...),
		source:     source,
	}
	s.identities = append(s.identities, value)
	return value
}

func (s *serverState) principalForUserIDLocked(userID uint64) *principal {
	if registration := s.lobbyConnections[userID]; registration != nil {
		return registration.identity.principal
	}
	for _, value := range s.identities {
		if value.userID == userID {
			return value.principal
		}
	}
	for _, session := range s.sessions {
		if session.owner != nil && session.owner.userID == userID {
			return session.owner
		}
	}
	return nil
}

func (s *serverState) allocateConnectionID() uint64 {
	s.mu.Lock()
	defer s.mu.Unlock()
	value := s.nextConnectionID
	s.nextConnectionID++
	return value
}

func (s *serverState) identifyLobby(body []byte, source string) (*identity, uint32, []byte, error) {
	s.mu.RLock()
	candidates := make([]*identity, 0, len(s.identities))
	if source != "" {
		for index := len(s.identities) - 1; index >= 0; index-- {
			candidate := s.identities[index]
			if candidate.source == source {
				candidates = append(candidates, candidate)
			}
		}
	}
	for index := len(s.identities) - 1; index >= 0; index-- {
		candidate := s.identities[index]
		if source == "" || candidate.source != source {
			candidates = append(candidates, candidate)
		}
	}
	s.mu.RUnlock()
	for _, candidate := range candidates {
		packetCounter, plaintext, err := decryptLobbyFrame(body, candidate.sessionKey)
		if err == nil && looksLikeLobbyTask(plaintext) {
			return candidate, packetCounter, plaintext[4:], nil
		}
	}
	return nil, 0, nil, protocolError("no auth session decrypts the lobby frame")
}

func (s *serverState) transactionID() uint64 {
	s.mu.Lock()
	defer s.mu.Unlock()
	value := s.nextTransactionID
	s.nextTransactionID++
	return value
}

func (s *serverState) createSession(owner *identity, descriptor matchmakingDescriptor) ([]byte, error) {
	descriptor = cloneDescriptor(descriptor)
	s.mu.Lock()
	defer s.mu.Unlock()
	now := s.now()
	label := descriptor.gameA
	s.learnAddressFormatLocked(owner, descriptor.commonAddress)
	s.notePublishedRoomLocked(owner.principal, descriptor, now)
	s.releaseJoinerLocked(owner.userID, now, false, "published_session")
	replaced := s.deleteSessionsOwnedByLocked(owner.principal, false, "superseded_by_publish")
	deleted := s.deletedSessions[owner.principal]
	// BOZ does not send matchmaking task 2 when play begins. It deletes the
	// waiting room and republishes without another search; map browsing always
	// performs a typed search between those two operations.
	inferredInProgress := deleted != nil &&
		!deleted.searchedAfter &&
		now.Sub(deleted.deletedAt) >= 0 &&
		now.Sub(deleted.deletedAt) <= activeRepublishWindow
	var announcedJoiners map[uint64]time.Time
	if inferredInProgress {
		if mapHash, ok := deleted.descriptor.concreteMapHash(); ok {
			descriptor.gameA = mapHash
			descriptor.gameD = mapHash
		}
		mode := descriptor.mode()
		if mode == 0 {
			mode = deleted.descriptor.mode()
		}
		descriptor.gameE = mode | matchmakingInProgressFlag
		announcedJoiners = cloneRecentJoiners(deleted.announcedJoiners, now.Add(-joinAttemptTTL))
		players := deleted.descriptor.reportedPlayers()
		if current := descriptor.reportedPlayers(); current > players {
			players = current
		}
		if maximum := descriptor.maxPlayers(); players > maximum {
			players = maximum
		}
		descriptor.gameB = uint32(players)
	}
	delete(s.deletedSessions, owner.principal)
	if descriptor.playerID == owner.userID && descriptor.playerName != "" {
		owner.setName(descriptor.playerName)
	}
	sessionID := make([]byte, 8)
	binary.LittleEndian.PutUint64(sessionID, s.nextSessionID)
	s.nextSessionID++
	s.sessions[string(sessionID)] = &publishedSession{
		sessionID:          append([]byte(nil), sessionID...),
		owner:              owner.principal,
		label:              label,
		descriptor:         descriptor,
		announcedJoiners:   announcedJoiners,
		inferredInProgress: inferredInProgress,
		publishedAt:        now,
	}
	s.sessionOrder = append(s.sessionOrder, string(sessionID))
	if replaced != 0 {
		serverLog.info("replaced %d stale session(s) for %s", replaced, owner.name())
	}
	if inferredInProgress {
		serverLog.info("recognized active republish session=%x map=%s players=%d/%d",
			sessionID, mapName(descriptor.gameA), descriptor.reportedPlayers(), descriptor.maxPlayers())
	}
	return sessionID, nil
}

func (s *serverState) updateSession(owner *identity, sessionID []byte, descriptor matchmakingDescriptor) error {
	descriptor = cloneDescriptor(descriptor)
	s.mu.Lock()
	defer s.mu.Unlock()
	current := s.sessions[string(sessionID)]
	if current == nil {
		serverLog.info("session update ignored session=%x owner=%016x reason=not_found players=%d/%d state=%d map=%s",
			sessionID, owner.userID, descriptor.reportedPlayers(), descriptor.maxPlayers(), descriptor.gameE, mapName(descriptor.gameA))
		return nil
	}
	if current.owner != owner.principal {
		var hostID uint64
		if current.owner != nil {
			hostID = current.owner.userID
		}
		serverLog.warning("session update rejected session=%x requester=%016x host=%016x reason=not_owner",
			sessionID, owner.userID, hostID)
		return protocolError("matchmaking session is not owned by player")
	}
	oldPlayers := current.descriptor.reportedPlayers()
	newPlayers := descriptor.reportedPlayers()
	oldMap := current.descriptor.gameA
	oldState := current.descriptor.gameE
	addressChanged := !bytes.Equal(current.descriptor.commonAddress, descriptor.commonAddress)
	reservedBefore := s.reservedSlotsLocked(string(sessionID), current)
	if newPlayers > oldPlayers {
		s.confirmJoinAttemptsLocked(string(sessionID), oldPlayers, newPlayers)
		current.failedJoiners = nil
		current.joinCooldowns = nil
		current.owner.failedGuests = nil
	}
	if addressChanged {
		current.formatRetries = nil
		current.failedJoiners = nil
		current.joinCooldowns = nil
	}
	s.learnAddressFormatLocked(owner, descriptor.commonAddress)
	current.label = descriptor.gameA
	current.descriptor = descriptor
	if descriptor.playerID == owner.userID && descriptor.playerName != "" {
		owner.setName(descriptor.playerName)
	}
	serverLog.info("session state changed session=%x owner=%016x players=%d->%d capacity=%d state=%d->%d map=%s->%s reservations=%d->%d address_changed=%t",
		sessionID, owner.userID, oldPlayers, newPlayers, descriptor.maxPlayers(), oldState, descriptor.gameE,
		mapName(oldMap), mapName(descriptor.gameA), reservedBefore, s.reservedSlotsLocked(string(sessionID), current), addressChanged)
	return nil
}

func (s *serverState) sessionSnapshot(sessionID []byte) (matchmakingDescriptor, bool, bool) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	session := s.sessions[string(sessionID)]
	if session == nil {
		return matchmakingDescriptor{}, false, false
	}
	return cloneDescriptor(session.descriptor), session.inferredInProgress, true
}

func (s *serverState) deleteSession(owner *identity, sessionID []byte) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	current := s.sessions[string(sessionID)]
	if current == nil {
		serverLog.info("session removal skipped session=%x requester=%016x reason=not_found", sessionID, owner.userID)
		return true
	}
	if current.owner != owner.principal {
		var hostID uint64
		if current.owner != nil {
			hostID = current.owner.userID
		}
		serverLog.warning("session removal rejected session=%x requester=%016x host=%016x reason=not_owner",
			sessionID, owner.userID, hostID)
		return false
	}
	s.deleteSessionLocked(string(sessionID), true, "explicit_delete")
	return true
}

func (s *serverState) deleteSessionLocked(sessionID string, remember bool, reason string) {
	session := s.sessions[sessionID]
	if session != nil {
		var hostID uint64
		if session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("session removed session=%x host=%016x reason=%s map=%s mode=%d state=%d players=%d/%d reservations=%d failed_joiners=%d remembered=%t",
			session.sessionID, hostID, reason, mapName(session.descriptor.gameA), session.descriptor.mode(), session.descriptor.gameE,
			session.descriptor.reportedPlayers(), session.descriptor.maxPlayers(), s.reservedSlotsLocked(sessionID, session),
			len(session.failedJoiners), remember)
	}
	if remember && session != nil && session.owner != nil {
		joiners := cloneJoiners(session.announcedJoiners)
		for userID, joinedAt := range s.joinAttempts[sessionID] {
			if joiners == nil {
				joiners = make(map[uint64]time.Time)
			}
			joiners[userID] = joinedAt
		}
		s.deletedSessions[session.owner] = &deletedSession{
			descriptor:       cloneDescriptor(session.descriptor),
			deletedAt:        s.now(),
			announcedJoiners: joiners,
		}
	}
	delete(s.sessions, sessionID)
	delete(s.joinAttempts, sessionID)
	for index, current := range s.sessionOrder {
		if current == sessionID {
			s.sessionOrder = append(s.sessionOrder[:index], s.sessionOrder[index+1:]...)
			break
		}
	}
}

func (s *serverState) deleteSessionsOwnedByLocked(owner *principal, remember bool, reason string) int {
	if owner == nil {
		return 0
	}
	var stale []string
	for _, sessionID := range s.sessionOrder {
		session := s.sessions[sessionID]
		if session != nil && session.owner == owner {
			stale = append(stale, sessionID)
		}
	}
	for _, sessionID := range stale {
		s.deleteSessionLocked(sessionID, remember, reason)
	}
	return len(stale)
}

func (s *serverState) findSessions(limits ...int) []*publishedSession {
	criteria := matchmakingFindCriteria{}
	if len(limits) != 0 {
		criteria.limit = limits[0]
		criteria.hasLimit = true
	}
	return s.findSessionsFor(nil, criteria)
}

func (s *serverState) findSessionsFor(requester *identity, criteria matchmakingFindCriteria) []*publishedSession {
	limit := 0
	limited := criteria.hasLimit
	if limited {
		limit = criteria.limit
		if limit <= 0 {
			return []*publishedSession{}
		}
	}
	now := s.now()
	s.mu.Lock()
	if requester != nil {
		if criteria.hasMapHash || criteria.hasMode {
			s.noteMatchmakingSearchLocked(requester, now)
			requester.principal.status.noteSearch(criteria.mapHash, now)
			criteria.reconnect = s.isReconnectLocked(requester.principal, criteria)
		}
		s.sweepDisconnectedSessionsLocked()
	}
	s.sweepJoinAttemptsLocked(now)
	var ownMatch, inProgress, waiting, failed []*publishedSession
	hiddenReasons := make(map[string]int)
	for _, sessionID := range s.sessionOrder {
		if session := s.sessions[sessionID]; session != nil {
			joinFailed := false
			if requester != nil {
				visible, reason := s.sessionVisibleToLocked(sessionID, session, requester, criteria, now)
				joinFailed = reason == "cooldown"
				if !visible && !(joinFailed && criteria.reconnect) {
					hiddenReasons[reason]++
					continue
				}
			}
			result := &publishedSession{
				sessionID:  append([]byte(nil), session.sessionID...),
				owner:      session.owner,
				descriptor: cloneDescriptor(session.descriptor),
			}
			result.descriptor.commonAddress = s.addressForGuestLocked(session, requester)
			started := requester != nil && (criteria.hasMapHash || criteria.hasMode) && session.descriptor.inProgress()
			if criteria.reconnect {
				label := session.reconnectLabel(requester.principal.client)
				result.descriptor.gameA, result.descriptor.gameD = label, label
				started = session.owner.status.started
			}
			switch {
			case criteria.reconnect && session.owner == requester.principal.status.match:
				ownMatch = append(ownMatch, result)
			case joinFailed:
				failed = append(failed, result)
			case started:
				inProgress = append(inProgress, result)
			default:
				waiting = append(waiting, result)
			}
		}
	}
	// Prefer rooms whose hosts are still in the lobby. Joining an active game is
	// the fallback only when no waiting room is available.
	choices := [][]*publishedSession{waiting, inProgress}
	if criteria.reconnect {
		choices = [][]*publishedSession{ownMatch, inProgress, waiting, failed}
	}
	sessions := []*publishedSession{}
	for _, choice := range choices {
		if len(choice) != 0 {
			sessions = choice
			break
		}
	}
	sort.SliceStable(sessions, func(i, j int) bool {
		return !sessions[i].owner.isUnreliable(now) && sessions[j].owner.isUnreliable(now)
	})
	if limited && len(sessions) > limit {
		sessions = sessions[:limit]
	}
	if requester != nil && (criteria.hasMapHash || criteria.hasMode) && len(sessions) != 0 {
		// BOZ attempts the room that inResponseOrder puts last, which is the
		// best one. A subsequent typed search therefore means that offer did
		// not join, unless the player announced a join to another room. But
		// "Reconnect" repeats its search many times before it joins.
		offeredSessionID := string(sessions[0].sessionID)
		if !criteria.reconnect {
			s.matchmakingOffers[requester.userID] = matchmakingOffer{
				sessionID: offeredSessionID,
				offeredAt: now,
			}
		}
		offered := s.sessions[offeredSessionID]
		var hostID uint64
		reserved := 0
		openSlots := 0
		if offered != nil {
			if offered.owner != nil {
				hostID = offered.owner.userID
			}
			reserved = s.reservedSlotsLocked(offeredSessionID, offered)
			openSlots = offered.descriptor.availableSlots() - reserved
			if openSlots < 0 {
				openSlots = 0
			}
		}
		serverLog.info("matchmaking offer joiner=%016x name=%q source=%s session=%x host=%016x map=%s mode=%d state=%d players=%d/%d reservations=%d open_slots=%d results=%d hidden=%s",
			requester.userID, requester.name(), requester.sourceAddress(), sessions[0].sessionID, hostID,
			mapName(sessions[0].descriptor.gameA), sessions[0].descriptor.mode(), sessions[0].descriptor.gameE,
			sessions[0].descriptor.reportedPlayers(), sessions[0].descriptor.maxPlayers(), reserved, openSlots,
			len(sessions), formatReasonCounts(hiddenReasons))
		serverLog.info("matchmaking offer descriptor joiner=%016x session=%x common_address=%x base_a=%d base_b=%d game_a=%08x game_b=%d player_id=%016x player_name=%q game_c=%d game_d=%08x game_e=%d",
			requester.userID, sessions[0].sessionID, sessions[0].descriptor.commonAddress,
			sessions[0].descriptor.baseA, sessions[0].descriptor.baseB, sessions[0].descriptor.gameA,
			sessions[0].descriptor.gameB, sessions[0].descriptor.playerID, sessions[0].descriptor.playerName,
			sessions[0].descriptor.gameC, sessions[0].descriptor.gameD, sessions[0].descriptor.gameE)
	} else if requester != nil && (criteria.hasMapHash || criteria.hasMode) {
		serverLog.info("matchmaking offer joiner=%016x name=%q source=%s result=none map=%s mode=%d candidates=%d hidden=%s",
			requester.userID, requester.name(), requester.sourceAddress(), mapName(criteria.mapHash), criteria.mode,
			len(s.sessionOrder), formatReasonCounts(hiddenReasons))
	}
	fixtureClones := s.fixtureClones
	s.mu.Unlock()
	if fixtureClones != 0 && len(sessions) != 0 {
		source := sessions[0]
		for index := 0; index < fixtureClones; index++ {
			if limited && len(sessions) >= limit {
				break
			}
			descriptor := cloneDescriptor(source.descriptor)
			descriptor.playerID = uint64(0xF0000000 + index)
			descriptor.playerName = fmt.Sprintf("Fixture%d", index+1)
			sessionID := make([]byte, 8)
			binary.LittleEndian.PutUint64(sessionID, uint64(0xF000000000000000)+uint64(index))
			sessions = append(sessions, &publishedSession{sessionID: sessionID, descriptor: descriptor})
		}
	}
	return sessions
}

// inResponseOrder arranges rooms, best first, for a matchmaking response. All
// releases swap the first and last room, shuffle the others, and then attempt
// only the first one, so the best room goes last.
func inResponseOrder(sessions []*publishedSession) []*publishedSession {
	result := make([]*publishedSession, len(sessions))
	for index, session := range sessions {
		result[len(sessions)-1-index] = session
	}
	return result
}

func (s *serverState) reservedSlotsLocked(sessionID string, session *publishedSession) int {
	if session == nil {
		return 0
	}
	reserved := len(session.announcedJoiners)
	for userID := range s.joinAttempts[sessionID] {
		if _, announced := session.announcedJoiners[userID]; !announced {
			reserved++
		}
	}
	return reserved
}

func (s *serverState) sessionVisibleToLocked(
	sessionID string,
	session *publishedSession,
	requester *identity,
	criteria matchmakingFindCriteria,
	now time.Time,
) (bool, string) {
	// The host's legacy unfiltered lookup renders its own room. The Vita's
	// normal map/mode search must not offer that room back as a join target.
	typedSearch := criteria.hasMapHash || criteria.hasMode
	if typedSearch && session.owner != nil && session.owner.userID == requester.userID {
		return false, "self"
	}
	if session.owner == nil || s.lobbyConnections[session.owner.userID] == nil {
		return false, "host_disconnected"
	}
	if !typedSearch {
		return true, ""
	}
	if criteria.reconnect {
		if !requester.principal.canReconnectTo(session, criteria.mapHash) {
			return false, "map_mismatch"
		}
	} else if criteria.hasMapHash && criteria.mapHash != matchmakingAnyMapHash &&
		session.descriptor.gameA != criteria.mapHash && session.descriptor.gameD != criteria.mapHash {
		return false, "map_mismatch"
	} else if requester.principal != nil && !requester.principal.client.canLoadMap(session.descriptor.gameA) {
		return false, "map_not_installed"
	}
	if criteria.hasMode && session.descriptor.mode() != criteria.mode&matchmakingModeMask {
		return false, "mode_mismatch"
	}
	if session.descriptor.hasReportedFullRoster() {
		return false, "roster_full"
	}
	attempts := s.joinAttempts[sessionID]
	if _, attempted := attempts[requester.userID]; attempted {
		return false, "prior_attempt"
	}
	reservedSlots := s.reservedSlotsLocked(sessionID, session)
	if reservedSlots >= session.descriptor.availableSlots() {
		return false, "reservations_full"
	}
	if retryAt, coolingDown := session.joinCooldowns[requester.userID]; coolingDown {
		if now.Before(retryAt) {
			return false, "cooldown"
		}
		var hostID uint64
		if session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("join cooldown expired joiner=%016x session=%x host=%016x overdue_ms=%d",
			requester.userID, session.sessionID, hostID, now.Sub(retryAt).Milliseconds())
		delete(session.joinCooldowns, requester.userID)
	}
	return true, ""
}

func (s *serverState) sweepDisconnectedSessionsLocked() {
	var disconnected []string
	for _, sessionID := range s.sessionOrder {
		session := s.sessions[sessionID]
		if session == nil || session.owner == nil || s.lobbyConnections[session.owner.userID] == nil {
			disconnected = append(disconnected, sessionID)
		}
	}
	for _, sessionID := range disconnected {
		session := s.sessions[sessionID]
		if session != nil {
			serverLog.warning("garbage collecting session=%x without a connected host", session.sessionID)
		}
		s.deleteSessionLocked(sessionID, false, "host_disconnected")
	}
}

func (s *serverState) sweepJoinAttemptsLocked(now time.Time) {
	cutoff := now.Add(-joinAttemptTTL)
	for sessionID, attempts := range s.joinAttempts {
		session := s.sessions[sessionID]
		if session == nil {
			delete(s.joinAttempts, sessionID)
			continue
		}
		for userID, attemptedAt := range attempts {
			if attemptedAt.After(cutoff) {
				continue
			}
			delete(attempts, userID)
			if _, announced := session.announcedJoiners[userID]; !announced {
				var hostID uint64
				if session.owner != nil {
					hostID = session.owner.userID
				}
				serverLog.info("join reservation expired joiner=%016x session=%x host=%016x reservation_kind=attempt age_ms=%d players=%d/%d",
					userID, session.sessionID, hostID, now.Sub(attemptedAt).Milliseconds(),
					session.descriptor.reportedPlayers(), session.descriptor.maxPlayers())
			}
		}
		if len(attempts) == 0 {
			delete(s.joinAttempts, sessionID)
		}
	}
	for _, session := range s.sessions {
		if session == nil {
			continue
		}
		for userID, announcedAt := range session.announcedJoiners {
			if announcedAt.After(cutoff) {
				continue
			}
			delete(session.announcedJoiners, userID)
			var hostID uint64
			if session.owner != nil {
				hostID = session.owner.userID
				// The guest neither searched again nor disconnected, so it
				// most likely joined. Hosts do not always report that.
				session.owner.failedGuests = nil
			}
			serverLog.info("join reservation expired joiner=%016x session=%x host=%016x reservation_kind=announcement age_ms=%d players=%d/%d",
				userID, session.sessionID, hostID, now.Sub(announcedAt).Milliseconds(),
				session.descriptor.reportedPlayers(), session.descriptor.maxPlayers())
		}
		if len(session.announcedJoiners) == 0 {
			session.announcedJoiners = nil
		}
	}
}

func (s *serverState) noteMatchmakingSearchLocked(requester *identity, now time.Time) {
	if deleted := s.deletedSessions[requester.principal]; deleted != nil {
		deleted.searchedAfter = true
	}
	s.releaseJoinerLocked(requester.userID, now, true, "repeat_search")
	s.sweepMatchmakingOffersLocked(now)
	offer, offered := s.matchmakingOffers[requester.userID]
	delete(s.matchmakingOffers, requester.userID)
	if !offered || now.Before(offer.offeredAt) || now.Sub(offer.offeredAt) > failedJoinCooldown {
		return
	}
	if s.recordFailedJoinLocked(offer.sessionID, requester.userID, now, "repeat_search") {
		s.deleteUnreachableSessionLocked(offer.sessionID)
	}
}

func (s *serverState) sweepMatchmakingOffersLocked(now time.Time) {
	cutoff := now.Add(-failedJoinCooldown)
	for userID, offer := range s.matchmakingOffers {
		if offer.offeredAt.Before(cutoff) {
			serverLog.info("matchmaking offer expired joiner=%016x session=%x age_ms=%d",
				userID, offer.sessionID, now.Sub(offer.offeredAt).Milliseconds())
			delete(s.matchmakingOffers, userID)
		}
	}
}

func (s *serverState) recordFailedJoinLocked(sessionID string, userID uint64, now time.Time, reason string) bool {
	session := s.sessions[sessionID]
	if session == nil {
		return false
	}
	if session.failedJoiners == nil {
		session.failedJoiners = make(map[uint64]struct{})
	}
	if s.retryOtherFormatLocked(session, userID, now) {
		return false
	}
	if session.owner != nil {
		if session.owner.failedGuests == nil {
			session.owner.failedGuests = make(map[uint64]time.Time)
		}
		session.owner.failedGuests[userID] = now
	}
	_, alreadyRecorded := session.failedJoiners[userID]
	session.failedJoiners[userID] = struct{}{}
	if session.joinCooldowns == nil {
		session.joinCooldowns = make(map[uint64]time.Time)
	}
	retryAt := now.Add(failedJoinCooldown)
	previousRetryAt, hadCooldown := session.joinCooldowns[userID]
	session.joinCooldowns[userID] = retryAt
	if !alreadyRecorded || !hadCooldown || !previousRetryAt.Equal(retryAt) {
		var hostID uint64
		if session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("join failed joiner=%016x session=%x host=%016x reason=%s distinct=%t failed_joiners=%d threshold=%d cooldown_ms=%d players=%d/%d reservations=%d",
			userID, session.sessionID, hostID, reason, !alreadyRecorded, len(session.failedJoiners), unreachableJoinFailures,
			failedJoinCooldown.Milliseconds(), session.descriptor.reportedPlayers(), session.descriptor.maxPlayers(),
			s.reservedSlotsLocked(sessionID, session))
	}
	return len(session.failedJoiners) >= unreachableJoinFailures
}

func (s *serverState) deleteUnreachableSessionLocked(sessionID string) {
	session := s.sessions[sessionID]
	if session == nil {
		return
	}
	var hostID uint64
	if session.owner != nil {
		hostID = session.owner.userID
	}
	serverLog.warning("garbage collecting unreachable session=%x host=%d failed_joiners=%d",
		session.sessionID, hostID, len(session.failedJoiners))
	s.deleteSessionLocked(sessionID, false, "unreachable_after_failed_joins")
}

func (s *serverState) releaseJoinerLocked(userID uint64, now time.Time, recordQuickFailure bool, reason string) {
	var unreachable []string
	for _, sessionID := range s.sessionOrder {
		session := s.sessions[sessionID]
		if session == nil {
			continue
		}
		attemptedAt, attempted := s.joinAttempts[sessionID][userID]
		if attempted {
			delete(s.joinAttempts[sessionID], userID)
			if len(s.joinAttempts[sessionID]) == 0 {
				delete(s.joinAttempts, sessionID)
			}
		}
		announcedAt, announced := session.announcedJoiners[userID]
		if announced {
			delete(session.announcedJoiners, userID)
		}
		if attempted || announced {
			reservedAt := attemptedAt
			if reservedAt.IsZero() || (!announcedAt.IsZero() && announcedAt.Before(reservedAt)) {
				reservedAt = announcedAt
			}
			var hostID uint64
			if session.owner != nil {
				hostID = session.owner.userID
			}
			serverLog.info("join reservation released joiner=%016x session=%x host=%016x reason=%s age_ms=%d attempted=%t announced=%t players=%d/%d reservations=%d",
				userID, session.sessionID, hostID, reason, now.Sub(reservedAt).Milliseconds(), attempted, announced,
				session.descriptor.reportedPlayers(), session.descriptor.maxPlayers(), s.reservedSlotsLocked(sessionID, session))
		}
		failedQuickly := attempted && now.Sub(attemptedAt) <= joinAttemptTTL
		failedQuickly = failedQuickly || announced && now.Sub(announcedAt) <= joinAttemptTTL
		if recordQuickFailure && failedQuickly && s.recordFailedJoinLocked(sessionID, userID, now, reason) {
			unreachable = append(unreachable, sessionID)
		}
	}
	for _, sessionID := range unreachable {
		s.deleteUnreachableSessionLocked(sessionID)
	}
}

func (s *serverState) confirmJoinAttemptsLocked(sessionID string, oldPlayers, newPlayers int) {
	count := newPlayers - oldPlayers
	attempts := s.joinAttempts[sessionID]
	session := s.sessions[sessionID]
	confirmed := 0
	for count > 0 {
		var oldestUserID uint64
		var oldest time.Time
		for userID, attemptedAt := range attempts {
			if oldest.IsZero() || attemptedAt.Before(oldest) {
				oldestUserID = userID
				oldest = attemptedAt
			}
		}
		if session != nil {
			for userID, announcedAt := range session.announcedJoiners {
				if oldest.IsZero() || announcedAt.Before(oldest) {
					oldestUserID = userID
					oldest = announcedAt
				}
			}
		}
		if oldest.IsZero() {
			break
		}
		delete(attempts, oldestUserID)
		if session != nil {
			delete(session.announcedJoiners, oldestUserID)
		}
		var hostID uint64
		if session != nil && session.owner != nil {
			hostID = session.owner.userID
		}
		var sessionBytes []byte
		if session != nil {
			sessionBytes = session.sessionID
		} else {
			sessionBytes = []byte(sessionID)
		}
		serverLog.info("join reservation confirmed joiner=%016x session=%x host=%016x age_ms=%d players=%d->%d ordinal=%d",
			oldestUserID, sessionBytes, hostID, s.now().Sub(oldest).Milliseconds(), oldPlayers, newPlayers, confirmed+1)
		confirmed++
		count--
	}
	if count > 0 {
		var hostID uint64
		if session != nil && session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("join roster increase unmatched session=%x host=%016x players=%d->%d unmatched=%d",
			sessionID, hostID, oldPlayers, newPlayers, count)
	}
	if len(attempts) == 0 {
		delete(s.joinAttempts, sessionID)
	}
	if session != nil && len(session.announcedJoiners) == 0 {
		session.announcedJoiners = nil
	}
}

func (s *serverState) recordJoinAttempt(sessionID string, requester *identity) {
	if sessionID == "" || requester == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	session := s.sessions[sessionID]
	if session == nil {
		serverLog.info("join reservation rejected joiner=%016x name=%q source=%s session=%x reason=session_missing",
			requester.userID, requester.name(), requester.sourceAddress(), sessionID)
		return
	}
	if offer, offered := s.matchmakingOffers[requester.userID]; offered && offer.sessionID != sessionID {
		// The player chose another room, so a failure is not the offered one's.
		delete(s.matchmakingOffers, requester.userID)
	}
	now := s.now()
	s.sweepJoinAttemptsLocked(now)
	if _, announced := session.announcedJoiners[requester.userID]; announced {
		var hostID uint64
		if session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("join reservation unchanged joiner=%016x name=%q source=%s session=%x host=%016x reason=duplicate reservations=%d",
			requester.userID, requester.name(), requester.sourceAddress(), session.sessionID, hostID,
			s.reservedSlotsLocked(sessionID, session))
		return
	}
	reserved := s.reservedSlotsLocked(sessionID, session)
	if session.descriptor.hasReportedFullRoster() {
		var hostID uint64
		if session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("join reservation rejected joiner=%016x name=%q source=%s session=%x host=%016x reason=roster_full players=%d/%d reservations=%d",
			requester.userID, requester.name(), requester.sourceAddress(), session.sessionID, hostID,
			session.descriptor.reportedPlayers(), session.descriptor.maxPlayers(), reserved)
		return
	}
	if reserved >= session.descriptor.availableSlots() {
		var hostID uint64
		if session.owner != nil {
			hostID = session.owner.userID
		}
		serverLog.info("join reservation rejected joiner=%016x name=%q source=%s session=%x host=%016x reason=reservations_full players=%d/%d reservations=%d",
			requester.userID, requester.name(), requester.sourceAddress(), session.sessionID, hostID,
			session.descriptor.reportedPlayers(), session.descriptor.maxPlayers(), reserved)
		return
	}
	// Delivery of the endpoint announcement only proves that the host received
	// the lobby message. Gameplay UDP is direct, so keep a bounded reservation
	// without changing the host-authoritative roster in descriptor.gameB.
	if session.announcedJoiners == nil {
		session.announcedJoiners = make(map[uint64]time.Time)
	}
	session.announcedJoiners[requester.userID] = now
	attempts := s.joinAttempts[sessionID]
	if attempts == nil {
		attempts = make(map[uint64]time.Time)
		s.joinAttempts[sessionID] = attempts
	}
	attempts[requester.userID] = now
	var hostID uint64
	if session.owner != nil {
		hostID = session.owner.userID
	}
	serverLog.info("join reservation created joiner=%016x name=%q source=%s session=%x host=%016x ttl_ms=%d players=%d/%d reservations=%d",
		requester.userID, requester.name(), requester.sourceAddress(), session.sessionID, hostID, joinAttemptTTL.Milliseconds(),
		session.descriptor.reportedPlayers(), session.descriptor.maxPlayers(), s.reservedSlotsLocked(sessionID, session))
}

func (s *serverState) registerLobby(value *identity, connection *lobbyConnection) {
	s.mu.Lock()
	previous := s.lobbyConnections[value.userID]
	s.lobbyConnections[value.userID] = &lobbyRegistration{value, connection}
	s.mu.Unlock()
	if previous != nil && previous.connection != connection {
		serverLog.info("lobby connection superseded user=%016x name=%q source=%s previous_remote=%v new_remote=%v",
			value.userID, value.name(), value.sourceAddress(), previous.connection.address, connection.address)
		previous.connection.close(protocolError("lobby connection superseded"))
	}
}

func (s *serverState) unregisterLobby(value *identity, connection *lobbyConnection) {
	s.mu.Lock()
	defer s.mu.Unlock()
	registration := s.lobbyConnections[value.userID]
	if registration == nil || registration.identity != value || registration.connection != connection {
		return
	}
	delete(s.lobbyConnections, value.userID)
	if value.principal != nil {
		value.principal.status.joinedHost = nil
	}
	s.releaseJoinerLocked(value.userID, s.now(), false, "lobby_disconnect")
	removed := s.deleteSessionsOwnedByLocked(value.principal, false, "host_disconnect")
	delete(s.deletedSessions, value.principal)
	serverLog.info("lobby registration removed user=%016x name=%q source=%s remote=%v sessions_removed=%d",
		value.userID, value.name(), value.sourceAddress(), connection.address, removed)
}

func (s *serverState) routeGlobalMessage(sender *identity, recipientID uint64, message []byte) bool {
	s.mu.RLock()
	var registration *lobbyRegistration
	sessionID := ""
	sessionMatch := "direct_recipient"
	for _, currentSessionID := range s.sessionOrder {
		session := s.sessions[currentSessionID]
		if session == nil || session.owner == nil {
			continue
		}
		if session.descriptor.playerID != recipientID && session.owner.userID != recipientID {
			continue
		}
		registration = s.lobbyConnections[session.owner.userID]
		sessionID = currentSessionID
		sessionMatch = "owner"
		if session.descriptor.playerID == recipientID {
			sessionMatch = "descriptor_player"
		}
		break
	}
	if registration == nil {
		registration = s.lobbyConnections[recipientID]
	}
	s.mu.RUnlock()
	peerAnnouncement := isPeerJoinAnnouncement(message)
	if corrected, changed := correctJoinAnnouncement(message, sender.sourceAddress()); changed {
		serverLog.info("peer announcement corrected sender=%016x name=%q original=%q corrected=%q",
			sender.userID, sender.name(), message, corrected)
		message = corrected
		s.mu.Lock()
		if sender.principal != nil && sender.principal.addressFormat == addressFormatUnknown {
			sender.principal.addressFormat = addressFormatIOS
		}
		s.mu.Unlock()
	}
	if peerAnnouncement {
		s.mu.RLock()
		var host hostAddress
		if session := s.sessions[sessionID]; session != nil {
			host, _ = parseHostAddress(session.descriptor.commonAddress)
		}
		completed, changed := s.completeJoinAnnouncementLocked(sender, host, message)
		s.mu.RUnlock()
		if changed {
			serverLog.info("peer announcement completed sender=%016x name=%q completed=%q",
				sender.userID, sender.name(), completed)
			message = completed
		} else if blankJoinAnnouncementPattern.Match(message) {
			serverLog.info("peer announcement left blank sender=%016x name=%q", sender.userID, sender.name())
		}
	}
	if registration == nil {
		if peerAnnouncement {
			serverLog.info("peer announcement sender=%016x name=%q source=%s recipient=%016x session=%x session_match=%s delivered=false reason=recipient_offline payload=%x",
				sender.userID, sender.name(), sender.sourceAddress(), recipientID, sessionID, sessionMatch, message)
		}
		return false
	}
	if err := registration.connection.send(globalInstantMessage(sender.userID, sender.name(), recipientID, message)); err != nil {
		if peerAnnouncement {
			serverLog.info("peer announcement sender=%016x name=%q source=%s recipient=%016x host=%016x session=%x session_match=%s delivered=false reason=write_failed error=%q payload=%x",
				sender.userID, sender.name(), sender.sourceAddress(), recipientID, registration.identity.userID,
				sessionID, sessionMatch, err, message)
		}
		s.unregisterLobby(registration.identity, registration.connection)
		return false
	}
	if peerAnnouncement {
		serverLog.info("peer announcement sender=%016x name=%q source=%s recipient=%016x host=%016x session=%x session_match=%s delivered=true payload=%x",
			sender.userID, sender.name(), sender.sourceAddress(), recipientID, registration.identity.userID,
			sessionID, sessionMatch, message)
	}
	if peerAnnouncement {
		s.noteJoinMessage(sender, registration.identity.principal)
	}
	if sessionID != "" && peerAnnouncement {
		s.recordJoinAttempt(sessionID, sender)
	}
	return true
}

func isPeerJoinAnnouncement(message []byte) bool {
	return len(message) > 1 && message[0] == 'C'
}

func (s *serverState) announceFixturePeer(owner *identity) bool {
	if s.fixturePeer == nil {
		return false
	}
	s.mu.RLock()
	registration := s.lobbyConnections[owner.userID]
	s.mu.RUnlock()
	if registration == nil {
		return false
	}
	frame := globalInstantMessage(s.fixtureUserID, "FixturePeer", owner.userID, s.fixturePeer.announcement())
	return registration.connection.send(frame) == nil
}

type tcpServer struct {
	listener    net.Listener
	state       *serverState
	closeOnce   sync.Once
	wg          sync.WaitGroup
	mu          sync.Mutex
	connections map[net.Conn]struct{}
	closed      bool
}

func newTCPServer(bindHost string, port int, state *serverState) (*tcpServer, error) {
	listener, err := net.Listen("tcp4", net.JoinHostPort(bindHost, strconv.Itoa(port)))
	if err != nil {
		return nil, err
	}
	return &tcpServer{listener: listener, state: state, connections: make(map[net.Conn]struct{})}, nil
}

func (s *tcpServer) address() *net.TCPAddr {
	return s.listener.Addr().(*net.TCPAddr)
}

func (s *tcpServer) serve() error {
	for {
		connection, err := s.listener.Accept()
		if err != nil {
			if errors.Is(err, net.ErrClosed) {
				return nil
			}
			return err
		}
		s.mu.Lock()
		if s.closed {
			s.mu.Unlock()
			_ = connection.Close()
			continue
		}
		s.connections[connection] = struct{}{}
		s.wg.Add(1)
		s.mu.Unlock()
		go func() {
			defer func() {
				s.mu.Lock()
				delete(s.connections, connection)
				s.mu.Unlock()
				s.wg.Done()
			}()
			s.handle(connection)
		}()
	}
}

func (s *tcpServer) close() {
	s.closeOnce.Do(func() {
		_ = s.listener.Close()
		s.mu.Lock()
		s.closed = true
		for connection := range s.connections {
			_ = connection.Close()
		}
		s.mu.Unlock()
		s.wg.Wait()
	})
}

type readFrameResult struct {
	body     []byte
	preamble string
	eof      bool
}

func readExact(connection net.Conn, size int) ([]byte, bool, error) {
	value := make([]byte, size)
	_, err := io.ReadFull(connection, value)
	if errors.Is(err, io.EOF) || errors.Is(err, io.ErrUnexpectedEOF) {
		return nil, true, nil
	}
	return value, false, err
}

func readTCPFrame(connection net.Conn, allowInitialPreamble bool, maxFrameSize uint32) (readFrameResult, error) {
	header, eof, err := readExact(connection, 4)
	if err != nil || eof {
		return readFrameResult{eof: eof}, err
	}
	preamble := ""
	if allowInitialPreamble && bytes.Equal(header, []byte{0, 0, 0, 0}) {
		serverLog.debugf("tcp %s auth preamble", connection.RemoteAddr())
		preamble = "auth"
		header, eof, err = readExact(connection, 4)
		if err != nil || eof {
			return readFrameResult{eof: eof}, err
		}
	} else if allowInitialPreamble && binary.LittleEndian.Uint32(header) == lobbyProtocolVersion {
		limit, readEOF, readErr := readExact(connection, 4)
		if readErr != nil || readEOF {
			return readFrameResult{eof: readEOF}, readErr
		}
		serverLog.debugf("tcp %s lobby preamble version=%d limit=%d", connection.RemoteAddr(), lobbyProtocolVersion,
			binary.LittleEndian.Uint32(limit))
		preamble = "lobby"
		header, eof, err = readExact(connection, 4)
		if err != nil || eof {
			return readFrameResult{eof: eof}, err
		}
	}
	size := binary.LittleEndian.Uint32(header)
	if size > maxFrameSize {
		return readFrameResult{}, protocolError("invalid frame size %d", size)
	}
	if size == 0 {
		return readFrameResult{body: []byte{}, preamble: preamble}, nil
	}
	body, eof, err := readExact(connection, int(size))
	if err != nil || eof {
		return readFrameResult{eof: eof}, err
	}
	head := body
	if len(head) > 32 {
		head = head[:32]
	}
	serverLog.debugf("tcp %s frame size=%d kind=%d head=%x", connection.RemoteAddr(), len(body), body[0], head)
	if body[0] == 1 {
		serverLog.debugf("tcp %s encrypted frame=%x", connection.RemoteAddr(), body)
	}
	return readFrameResult{body: body, preamble: preamble}, nil
}

func writeAll(connection net.Conn, data []byte) error {
	for len(data) != 0 {
		written, err := connection.Write(data)
		if err != nil {
			return err
		}
		if written == 0 {
			return io.ErrUnexpectedEOF
		}
		data = data[written:]
	}
	return nil
}

func writeAllWithTimeout(connection net.Conn, data []byte, timeout time.Duration) error {
	_ = connection.SetWriteDeadline(time.Now().Add(timeout))
	err := writeAll(connection, data)
	_ = connection.SetWriteDeadline(time.Time{})
	return err
}

func remoteIP(address net.Addr) string {
	if value, ok := address.(*net.TCPAddr); ok {
		return value.IP.String()
	}
	host, _, err := net.SplitHostPort(address.String())
	if err != nil {
		return ""
	}
	return host
}

func (s *tcpServer) handle(connection net.Conn) {
	defer connection.Close()
	_ = connection.SetReadDeadline(time.Now().Add(30 * time.Second))
	var currentIdentity *identity
	lobby := &lobbyConnection{conn: connection, address: connection.RemoteAddr(), connectedAt: s.state.now()}
	var connectionID uint64
	sentConnectionID := false
	firstFrame := true
	defer func() {
		if currentIdentity != nil {
			s.state.unregisterLobby(currentIdentity, lobby)
			serverLog.info("lobby connection ended connection=%d user=%016x name=%q source=%s remote=%s",
				connectionID, currentIdentity.userID, currentIdentity.name(), currentIdentity.sourceAddress(), connection.RemoteAddr())
		} else {
			serverLog.info("tcp connection ended remote=%s authenticated_lobby=false", connection.RemoteAddr())
		}
	}()
	readTimeout := 30 * time.Second
	for {
		_ = connection.SetReadDeadline(time.Now().Add(readTimeout))
		result, err := readTCPFrame(connection, firstFrame, maxTCPFrameSize)
		firstFrame = false
		if err != nil {
			serverLog.info("client %s closed: %v", connection.RemoteAddr(), err)
			return
		}
		if result.eof {
			serverLog.info("client %s closed: eof", connection.RemoteAddr())
			return
		}
		if len(result.body) == 0 {
			if err := lobby.send(make([]byte, 4)); err != nil {
				return
			}
			continue
		}
		body := result.body
		if result.preamble == "lobby" {
			if body[0] != 0 {
				serverLog.info("client %s closed: encrypted lobby login", connection.RemoteAddr())
				return
			}
			authBlob, err := parseLobbyLogin(body[1:])
			if err != nil {
				serverLog.info("client %s closed: %v", connection.RemoteAddr(), err)
				return
			}
			head := authBlob
			if len(head) > 16 {
				head = head[:16]
			}
			serverLog.debugf("tcp %s lobby login auth=%x", connection.RemoteAddr(), head)
			if ticket, ticketErr := parseAuthTicket(authBlob); ticketErr == nil {
				currentIdentity = s.state.restoreIdentityFromTicket(ticket, remoteIP(connection.RemoteAddr()))
				s.state.registerLobby(currentIdentity, lobby)
				readTimeout = lobbyReadTimeout
				serverLog.info("lobby client %s authenticated from login ticket", currentIdentity.name())
			} else {
				serverLog.debugf("tcp %s lobby login ticket unavailable: %v", connection.RemoteAddr(), ticketErr)
			}
			connectionID = s.state.allocateConnectionID()
			if currentIdentity != nil {
				serverLog.info("lobby connection registered connection=%d user=%016x name=%q source=%s remote=%s authentication=ticket",
					connectionID, currentIdentity.userID, currentIdentity.name(), currentIdentity.sourceAddress(), connection.RemoteAddr())
			} else {
				serverLog.info("lobby connection pending identity connection=%d remote=%s authentication=legacy_login_blob",
					connectionID, connection.RemoteAddr())
			}
			message := append([]byte{4}, (&byteWriter{}).uint64(connectionID).bytes()...)
			if err := lobby.send(plainFrame(message)); err != nil {
				return
			}
			sentConnectionID = true
			readTimeout = lobbyReadTimeout
			continue
		}
		if body[0] == 0 {
			if err := s.handleAuth(connection, body[1:]); err != nil {
				serverLog.info("client %s closed: %v", connection.RemoteAddr(), err)
				return
			}
			continue
		}
		if body[0] != 1 {
			serverLog.info("client %s closed: unknown transport kind %d", connection.RemoteAddr(), body[0])
			return
		}
		var payload []byte
		if currentIdentity == nil {
			identityValue, packetCounter, identifiedPayload, err := s.state.identifyLobby(body, remoteIP(connection.RemoteAddr()))
			if err != nil {
				serverLog.info("client %s closed: %v", connection.RemoteAddr(), err)
				return
			}
			currentIdentity = identityValue
			payload = identifiedPayload
			if connectionID == 0 {
				connectionID = s.state.allocateConnectionID()
			}
			s.state.registerLobby(currentIdentity, lobby)
			readTimeout = lobbyReadTimeout
			serverLog.info("lobby client %s authenticated at packet %d", currentIdentity.name(), packetCounter)
			serverLog.info("lobby connection registered connection=%d user=%016x name=%q source=%s remote=%s authentication=decrypted_frame packet=%d",
				connectionID, currentIdentity.userID, currentIdentity.name(), currentIdentity.sourceAddress(),
				connection.RemoteAddr(), packetCounter)
		} else {
			_, plaintext, err := decryptLobbyFrame(body, currentIdentity.sessionKey)
			if err != nil {
				serverLog.info("client %s closed: %v", connection.RemoteAddr(), err)
				return
			}
			payload = plaintext[4:]
		}
		if !sentConnectionID {
			message := append([]byte{4}, (&byteWriter{}).uint64(connectionID).bytes()...)
			if err := lobby.send(plainFrame(message)); err != nil {
				return
			}
			sentConnectionID = true
		}
		serverLog.debugf("lobby plaintext connection=%d user=%016x name=%q source=%s remote=%s payload=%x",
			connectionID, currentIdentity.userID, currentIdentity.name(), currentIdentity.sourceAddress(),
			connection.RemoteAddr(), payload)
		if err := s.handleLobby(currentIdentity, lobby, payload); err != nil {
			serverLog.info("client %s closed: %v", connection.RemoteAddr(), err)
			return
		}
	}
}

func (s *tcpServer) handleAuth(connection net.Conn, payload []byte) error {
	requestType := -1
	requestedUserID := uint64(0)
	if len(payload) != 0 {
		requestType = int(payload[0])
	}
	if requestType == 0 || requestType == 10 {
		request, err := parseAuthRequest(payload)
		if err != nil {
			serverLog.warning("could not parse login identity: %v", err)
		} else {
			requestedUserID = request.userID
			if request.titleID != titleID {
				serverLog.warning("auth request title ID is %d", request.titleID)
			}
		}
	}
	source := remoteIP(connection.RemoteAddr())
	value, err := s.state.createIdentityForSource(requestedUserID, source)
	if err != nil {
		return err
	}
	username := value.name()
	now := unixTime32()
	ticket, err := buildAuthTicket(value.sessionKey, value.userID, username, now, now+86400)
	if err != nil {
		return err
	}
	reply, err := authReply(17, authStatusOK, 0, ticket)
	if err != nil {
		return err
	}
	if err := writeAllWithTimeout(connection, reply, lobbyWriteTimeout); err != nil {
		return err
	}
	serverLog.info("auth type %d size=%d accepted as %s user=%016x", requestType, len(payload), username, value.userID)
	serverLog.info("auth identity type=%d user=%016x name=%q source=%s remote=%s session_key=%x",
		requestType, value.userID, username, value.sourceAddress(), connection.RemoteAddr(), value.sessionKey)
	serverLog.debugf("auth session %s key=%x", username, value.sessionKey)
	return nil
}

func (s *tcpServer) handleLobby(value *identity, connection *lobbyConnection, payload []byte) error {
	r := newByteReader(payload)
	serviceBytes, err := r.raw(1)
	if err != nil {
		return err
	}
	task, err := r.uint8()
	if err != nil {
		return err
	}
	service := serviceBytes[0]
	transactionID := s.state.transactionID()
	serverLog.debugf("lobby %s service=%d task=%d remaining=%d tx=%d", value.name(), service, task, r.remaining(), transactionID)

	if service == titleUtilitiesService && task == titleUtilitiesGetServerTime {
		result := (&byteWriter{}).uint32(unixTime32()).bytes()
		return connection.send(taskReply(transactionID, [][]byte{result}, nil, 0))
	}
	if service == messagingService && task == messagingSendGlobal {
		recipientID, err := r.uint64()
		if err != nil {
			return err
		}
		message, err := r.blob()
		if err != nil {
			return err
		}
		if err := connection.send(taskReply(transactionID, nil, nil, 0)); err != nil {
			return err
		}
		delivered := s.state.routeGlobalMessage(value, recipientID, message)
		serverLog.info("global message tx=%d %s -> %d bytes=%d accepted=true delivered=%t",
			transactionID, value.name(), recipientID, len(message), delivered)
		serverLog.info("global message payload tx=%d sender=%016x name=%q source=%s recipient=%016x bytes=%d accepted=true delivered=%t payload=%x",
			transactionID, value.userID, value.name(), value.sourceAddress(), recipientID, len(message), delivered, message)
		return nil
	}
	if service == eventLogService && task == eventLogRecordBin {
		event, err := r.blob()
		if err != nil {
			return err
		}
		eventType, err := r.uint32()
		if err != nil {
			return err
		}
		serverLog.info("event log user=%016x name=%q source=%s type=%d bytes=%d payload=%x",
			value.userID, value.name(), value.sourceAddress(), eventType, len(event), event)
		s.state.recordLoginReport(value, eventType, event)
		return connection.send(taskReply(transactionID, nil, nil, 0))
	}
	if service != matchmakingService {
		serverLog.info("service=%d task=%d tx=%d user=%016x generic_success=true",
			service, task, transactionID, value.userID)
		return connection.send(taskReply(transactionID, nil, nil, 0))
	}

	switch task {
	case matchmakingCreate:
		descriptor, err := readMatchmakingDescriptor(r)
		if err != nil {
			return err
		}
		sessionID, err := s.state.createSession(value, descriptor)
		if err != nil {
			return err
		}
		result := (&byteWriter{}).blob(sessionID).bytes()
		if err := connection.send(taskReply(transactionID, [][]byte{result}, nil, 0)); err != nil {
			return err
		}
		published, _, ok := s.state.sessionSnapshot(sessionID)
		if !ok {
			published = descriptor
		}
		serverLog.info("published tx=%d user=%016x name=%q session=%x map=%s mode=%d state=%d players=%d/%d ingame=%t",
			transactionID, value.userID, published.playerName, sessionID, mapName(published.gameA), published.mode(), published.gameE,
			published.reportedPlayers(), published.maxPlayers(), published.inProgress())
		serverLog.info("session descriptor published tx=%d owner=%016x name=%q source=%s session=%x common_address=%x base_a=%d base_b=%d game_a=%08x game_b=%d player_id=%016x player_name=%q game_c=%d game_d=%08x game_e=%d",
			transactionID, value.userID, value.name(), value.sourceAddress(), sessionID, published.commonAddress, published.baseA,
			published.baseB, published.gameA, published.gameB, published.playerID, published.playerName,
			published.gameC, published.gameD, published.gameE)
		if s.state.announceFixturePeer(value) {
			serverLog.info("fixture peer announced to %s", value.name())
		}
	case matchmakingUpdate:
		sessionID, err := r.blob()
		if err != nil {
			return err
		}
		descriptor, err := readMatchmakingDescriptor(r)
		if err != nil {
			return err
		}
		if err := s.state.updateSession(value, sessionID, descriptor); err != nil {
			return err
		}
		serverLog.info("session update tx=%d owner=%016x session=%x players=%d/%d state=%d map=%s",
			transactionID, value.userID, sessionID, descriptor.reportedPlayers(), descriptor.maxPlayers(),
			descriptor.gameE, mapName(descriptor.gameA))
		serverLog.info("session descriptor update tx=%d owner=%016x name=%q source=%s session=%x common_address=%x base_a=%d base_b=%d game_a=%08x game_b=%d player_id=%016x player_name=%q game_c=%d game_d=%08x game_e=%d",
			transactionID, value.userID, value.name(), value.sourceAddress(), sessionID, descriptor.commonAddress, descriptor.baseA,
			descriptor.baseB, descriptor.gameA, descriptor.gameB, descriptor.playerID, descriptor.playerName,
			descriptor.gameC, descriptor.gameD, descriptor.gameE)
		return connection.send(taskReply(transactionID, nil, nil, 0))
	case matchmakingDelete:
		sessionID, err := r.blob()
		if err != nil {
			return err
		}
		if !s.state.deleteSession(value, sessionID) {
			return protocolError("matchmaking session is not owned by player")
		}
		serverLog.info("deleted tx=%d owner=%016x session=%x", transactionID, value.userID, sessionID)
		return connection.send(taskReply(transactionID, nil, nil, 0))
	case matchmakingFind:
		criteria, err := readMatchmakingFindCriteria(r)
		if err != nil {
			return err
		}
		sessions := s.state.findSessionsFor(value, criteria)
		if criteria.hasMapHash || criteria.hasMode {
			sessions = inResponseOrder(sessions)
		}
		results := make([][]byte, 0, len(sessions))
		for _, session := range sessions {
			result := session.descriptor.writeSearchResult(&byteWriter{}, session.sessionID, 0).bytes()
			results = append(results, result)
		}
		active := 0
		for _, session := range sessions {
			if session.descriptor.inProgress() {
				active++
			}
		}
		total := uint32(len(results))
		if criteria.hasMapHash || criteria.hasMode {
			serverLog.info("find tx=%d requester=%016x name=%q returned=%d active=%d map=%s mode=%d",
				transactionID, value.userID, value.name(), len(results), active, mapName(criteria.mapHash), criteria.mode)
		} else {
			serverLog.info("find tx=%d requester=%016x name=%q returned=%d active=%d",
				transactionID, value.userID, value.name(), len(results), active)
		}
		return connection.send(taskReply(transactionID, results, &total, 0))
	default:
		serverLog.info("matchmaking task=%d tx=%d user=%016x generic_success=true",
			task, transactionID, value.userID)
		return connection.send(taskReply(transactionID, nil, nil, 0))
	}
	return nil
}

func readMatchmakingFindCriteria(r *byteReader) (matchmakingFindCriteria, error) {
	var criteria matchmakingFindCriteria
	if _, err := r.uint32(); err != nil {
		return criteria, err
	}
	if _, err := r.uint32(); err != nil {
		return criteria, err
	}
	limit, err := r.uint32()
	if err != nil {
		return criteria, err
	}
	if limit > 50 {
		limit = 50
	}
	criteria.limit = int(limit)
	criteria.hasLimit = true
	if r.remaining() >= 10 && r.data[r.offset] == typeUint32 && r.data[r.offset+5] == typeInt32 {
		mapHash, err := r.uint32()
		if err != nil {
			return criteria, err
		}
		criteria.mapHash = mapHash
		criteria.hasMapHash = true
	}
	if r.remaining() >= 5 && r.data[r.offset] == typeInt32 {
		mode, err := r.int32()
		if err != nil {
			return criteria, err
		}
		criteria.mode = mode
		criteria.hasMode = true
	}
	if r.remaining() >= 10 && (r.data[r.offset] == typeUint32 || r.data[r.offset] == typeInt32 || r.data[r.offset] == typeString || r.data[r.offset] == typeBlob) {
		serverLog.warning("matchmaking find has unparsed typed-looking tail bytes=%x", r.data[r.offset:])
	}
	return criteria, nil
}

type stunEndpoint struct {
	id           stunEndpointID
	conn         *net.UDPConn
	publicIP     net.IP
	port         int
	changeIP     *stunEndpoint
	changePort   *stunEndpoint
	changeIPPort *stunEndpoint
}

func newSTUNEndpoint(id stunEndpointID, ip net.IP, port int, publicIP net.IP) (*stunEndpoint, error) {
	conn, err := net.ListenUDP("udp4", &net.UDPAddr{IP: cloneIP(ip), Port: port})
	if err != nil {
		return nil, err
	}
	return &stunEndpoint{id: id, conn: conn, publicIP: cloneIP(publicIP), port: conn.LocalAddr().(*net.UDPAddr).Port}, nil
}

func newRemoteSTUNEndpoint(id stunEndpointID, ip net.IP, port int) (*stunEndpoint, error) {
	publicIP := ip.To4()
	if publicIP == nil || port <= 0 || port > 65535 {
		return nil, fmt.Errorf("invalid remote STUN endpoint %s:%d", ip, port)
	}
	return &stunEndpoint{id: id, publicIP: cloneIP(publicIP), port: port}, nil
}

func (e *stunEndpoint) isLocal() bool {
	return e != nil && e.conn != nil
}

func (e *stunEndpoint) localAddress() *net.UDPAddr {
	if e.conn == nil {
		return &net.UDPAddr{IP: cloneIP(e.publicIP), Port: e.port}
	}
	address := e.conn.LocalAddr().(*net.UDPAddr)
	return &net.UDPAddr{IP: cloneIP(address.IP), Port: address.Port}
}

func (e *stunEndpoint) responseEndpoint(changeIP, changePort bool) *stunEndpoint {
	if changeIP && changePort && e.changeIPPort != nil {
		return e.changeIPPort
	}
	if changeIP && e.changeIP != nil {
		return e.changeIP
	}
	if changePort && e.changePort != nil {
		return e.changePort
	}
	return e
}

func linkSTUNEndpointGrid(primary, primarySecondary, peer, peerSecondary *stunEndpoint) {
	primary.changeIP = peer
	primary.changePort = primarySecondary
	primary.changeIPPort = peerSecondary
	primarySecondary.changeIP = peerSecondary
	primarySecondary.changePort = primary
	primarySecondary.changeIPPort = peer
	peer.changeIP = primary
	peer.changePort = peerSecondary
	peer.changeIPPort = primarySecondary
	peerSecondary.changeIP = primarySecondary
	peerSecondary.changePort = peer
	peerSecondary.changeIPPort = primary
}

type udpControlServer struct {
	conn           *net.UDPConn
	primary        *stunEndpoint
	endpoints      []*stunEndpoint
	localEndpoints []*stunEndpoint
	endpointByID   map[stunEndpointID]*stunEndpoint
	control        *stunControlPeer
	onBinding      func(*net.UDPAddr) // set before serving
	closeOnce      sync.Once
}

func newUDPControlServer(bindHost string, port int) (*udpControlServer, error) {
	return newUDPControlServerWithSecondary(bindHost, port, 0, nil)
}

func newUDPControlServerFromEndpoints(primary *stunEndpoint, endpoints, localEndpoints []*stunEndpoint) *udpControlServer {
	byID := make(map[stunEndpointID]*stunEndpoint, len(endpoints))
	for _, endpoint := range endpoints {
		byID[endpoint.id] = endpoint
	}
	return &udpControlServer{
		conn:           primary.conn,
		primary:        primary,
		endpoints:      endpoints,
		localEndpoints: localEndpoints,
		endpointByID:   byID,
	}
}

func newUDPControlServerWithSecondary(bindHost string, port, secondaryPort int, secondaryIP net.IP) (*udpControlServer, error) {
	primaryIP := net.ParseIP(bindHost).To4()
	if primaryIP == nil {
		return nil, fmt.Errorf("invalid STUN bind address %q", bindHost)
	}
	primary, err := newSTUNEndpoint(stunEndpointPrimaryPort, primaryIP, port, nil)
	if err != nil {
		return nil, err
	}
	created := []*stunEndpoint{primary}
	server := newUDPControlServerFromEndpoints(primary, created, created)
	if secondaryIP == nil {
		return server, nil
	}
	cleanup := func(err error) (*udpControlServer, error) {
		for _, endpoint := range created {
			_ = endpoint.conn.Close()
		}
		return nil, err
	}
	secondaryIP = secondaryIP.To4()
	if secondaryIP == nil {
		return cleanup(fmt.Errorf("invalid secondary STUN address"))
	}
	if primaryIP.IsUnspecified() {
		return cleanup(fmt.Errorf("secondary STUN requires a concrete primary bind address"))
	}
	if primaryIP.Equal(secondaryIP) {
		return cleanup(fmt.Errorf("secondary STUN address must differ from primary"))
	}
	primaryPort := primary.localAddress().Port
	if secondaryPort != 0 && secondaryPort == primaryPort {
		return cleanup(fmt.Errorf("secondary STUN port must differ from primary"))
	}
	primarySecondary, err := newSTUNEndpoint(stunEndpointPrimarySecondaryPort, primaryIP, secondaryPort, primaryIP)
	if err != nil {
		return cleanup(err)
	}
	created = append(created, primarySecondary)
	secondaryPort = primarySecondary.localAddress().Port
	if secondaryPort == primaryPort {
		return cleanup(fmt.Errorf("secondary STUN port resolved to the primary port"))
	}
	secondaryPrimary, err := newSTUNEndpoint(stunEndpointPeerPort, secondaryIP, primaryPort, secondaryIP)
	if err != nil {
		return cleanup(err)
	}
	created = append(created, secondaryPrimary)
	secondaryBoth, err := newSTUNEndpoint(stunEndpointPeerSecondaryPort, secondaryIP, secondaryPort, secondaryIP)
	if err != nil {
		return cleanup(err)
	}
	created = append(created, secondaryBoth)
	primary.publicIP = cloneIP(primaryIP)
	linkSTUNEndpointGrid(primary, primarySecondary, secondaryPrimary, secondaryBoth)
	return newUDPControlServerFromEndpoints(primary,
		[]*stunEndpoint{primary, primarySecondary, secondaryPrimary, secondaryBoth},
		[]*stunEndpoint{primary, primarySecondary, secondaryPrimary, secondaryBoth}), nil
}

// newUDPControlServerWithPeer creates one half of the RFC3489 endpoint grid.
// The caller supplies the other VPS's public IPv4, while FRP carries responses
// that must originate from a socket owned by that other VPS.
func newUDPControlServerWithPeer(bindHost string, port, secondaryPort int, localPublicIP, peerIP net.IP, localPrimary bool) (*udpControlServer, error) {
	localBindIP := net.ParseIP(bindHost).To4()
	localPublicIP = localPublicIP.To4()
	peerIP = peerIP.To4()
	if localBindIP == nil || localPublicIP == nil || localPublicIP.IsUnspecified() || peerIP == nil || peerIP.IsUnspecified() || localPublicIP.Equal(peerIP) {
		return nil, fmt.Errorf("distributed STUN requires distinct concrete public IPv4 addresses")
	}
	if port <= 0 || port > 65535 || secondaryPort <= 0 || secondaryPort > 65535 || port == secondaryPort {
		return nil, fmt.Errorf("distributed STUN requires two distinct non-zero UDP ports")
	}
	var localPortID, localSecondaryID stunEndpointID
	if localPrimary {
		localPortID = stunEndpointPrimaryPort
		localSecondaryID = stunEndpointPrimarySecondaryPort
	} else {
		localPortID = stunEndpointPeerPort
		localSecondaryID = stunEndpointPeerSecondaryPort
	}
	localPort, err := newSTUNEndpoint(localPortID, localBindIP, port, localPublicIP)
	if err != nil {
		return nil, err
	}
	cleanup := func(err error) (*udpControlServer, error) {
		_ = localPort.conn.Close()
		return nil, err
	}
	localSecondary, err := newSTUNEndpoint(localSecondaryID, localBindIP, secondaryPort, localPublicIP)
	if err != nil {
		return cleanup(err)
	}
	var primary, primarySecondary, peer, peerSecondary *stunEndpoint
	if localPrimary {
		primary = localPort
		primarySecondary = localSecondary
		peer, err = newRemoteSTUNEndpoint(stunEndpointPeerPort, peerIP, port)
		if err != nil {
			_ = localSecondary.conn.Close()
			return cleanup(err)
		}
		peerSecondary, err = newRemoteSTUNEndpoint(stunEndpointPeerSecondaryPort, peerIP, secondaryPort)
	} else {
		primary, err = newRemoteSTUNEndpoint(stunEndpointPrimaryPort, peerIP, port)
		if err != nil {
			_ = localSecondary.conn.Close()
			return cleanup(err)
		}
		primarySecondary, err = newRemoteSTUNEndpoint(stunEndpointPrimarySecondaryPort, peerIP, secondaryPort)
		if err != nil {
			_ = localSecondary.conn.Close()
			return cleanup(err)
		}
		peer = localPort
		peerSecondary = localSecondary
	}
	if err != nil {
		_ = localSecondary.conn.Close()
		return cleanup(err)
	}
	linkSTUNEndpointGrid(primary, primarySecondary, peer, peerSecondary)
	return newUDPControlServerFromEndpoints(localPort,
		[]*stunEndpoint{primary, primarySecondary, peer, peerSecondary},
		[]*stunEndpoint{localPort, localSecondary}), nil
}

func (s *udpControlServer) setControl(control *stunControlPeer) {
	s.control = control
}

func (s *udpControlServer) address() *net.UDPAddr {
	return s.primary.localAddress()
}

func (s *udpControlServer) changedAddress() *net.UDPAddr {
	if s.primary == nil || s.primary.changeIPPort == nil {
		return nil
	}
	return s.advertisedAddress(s.primary.changeIPPort, nil)
}

func (s *udpControlServer) close() {
	s.closeOnce.Do(func() {
		if s.control != nil {
			s.control.close()
		}
		for _, endpoint := range s.localEndpoints {
			_ = endpoint.conn.Close()
		}
	})
}

func (s *udpControlServer) serve() error {
	errorsByEndpoint := make(chan error, len(s.localEndpoints))
	var wait sync.WaitGroup
	for _, endpoint := range s.localEndpoints {
		wait.Add(1)
		go func(value *stunEndpoint) {
			defer wait.Done()
			if err := s.serveEndpoint(value); err != nil {
				errorsByEndpoint <- err
				s.close()
			}
		}(endpoint)
	}
	wait.Wait()
	select {
	case err := <-errorsByEndpoint:
		return err
	default:
		return nil
	}
}

func (s *udpControlServer) serveEndpoint(endpoint *stunEndpoint) error {
	buffer := make([]byte, 65535)
	for {
		size, clientAddress, err := endpoint.conn.ReadFromUDP(buffer)
		if err != nil {
			if errors.Is(err, net.ErrClosed) {
				return nil
			}
			return err
		}
		request := append([]byte(nil), buffer[:size]...)
		s.handleSTUN(endpoint, request, clientAddress)
	}
}

func (s *udpControlServer) advertisedAddress(endpoint *stunEndpoint, clientAddress *net.UDPAddr) *net.UDPAddr {
	ip := cloneIP(endpoint.publicIP)
	if ip == nil {
		localAddress := endpoint.localAddress()
		ip = cloneIP(localAddress.IP)
		if ip == nil || ip.IsUnspecified() {
			if clientAddress != nil {
				ip = routeAddress(clientAddress.IP)
			}
		}
	}
	return &net.UDPAddr{IP: ip, Port: endpoint.localAddress().Port}
}

func (s *udpControlServer) handleSTUN(requestEndpoint *stunEndpoint, request []byte, clientAddress *net.UDPAddr) {
	if len(request) < 20 {
		return
	}
	messageType := binary.BigEndian.Uint16(request[0:2])
	bodySize := int(binary.BigEndian.Uint16(request[2:4]))
	if messageType != 1 || bodySize > len(request)-20 {
		return
	}
	if s.onBinding != nil {
		s.onBinding(clientAddress)
	}
	transactionID := request[4:20]
	changeIP, changePort := stunChangeRequest(request[:20+bodySize])
	responseEndpoint := requestEndpoint.responseEndpoint(changeIP, changePort)
	sourceAddress := s.advertisedAddress(responseEndpoint, clientAddress)
	changedEndpoint := responseEndpoint.changeIPPort
	if changedEndpoint == nil {
		changedEndpoint = responseEndpoint
	}
	changedAddress := s.advertisedAddress(changedEndpoint, clientAddress)
	attributes := addressAttribute(1, clientAddress.IP, clientAddress.Port)
	attributes = append(attributes, addressAttribute(4, sourceAddress.IP, sourceAddress.Port)...)
	attributes = append(attributes, addressAttribute(5, changedAddress.IP, changedAddress.Port)...)
	response := make([]byte, 20, 20+len(attributes))
	binary.BigEndian.PutUint16(response[0:2], 0x0101)
	binary.BigEndian.PutUint16(response[2:4], uint16(len(attributes)))
	copy(response[4:20], transactionID)
	response = append(response, attributes...)
	if err := s.sendSTUNResponse(responseEndpoint, clientAddress, response); err != nil {
		serverLog.warning("STUN response failed endpoint=%s client=%s: %v", responseEndpoint.id, clientAddress, err)
		return
	}
	route := "local_udp"
	if !responseEndpoint.isLocal() {
		route = "stun_control"
	}
	serverLog.info("STUN response queued client=%s request_endpoint=%s response_endpoint=%s source=%s changed=%s mapped=%s change_ip=%t change_port=%t transaction=%x bytes=%d route=%s",
		clientAddress, requestEndpoint.id, responseEndpoint.id, sourceAddress, changedAddress, clientAddress,
		changeIP, changePort, transactionID, len(response), route)
	serverLog.debugf("stun client=%s request=%s response=%s mapped=%s change-ip=%t change-port=%t tx=%x bytes=%d", clientAddress,
		requestEndpoint.localAddress(), responseEndpoint.localAddress(), clientAddress, changeIP, changePort, transactionID, len(response))
}

func (s *udpControlServer) sendSTUNResponse(endpoint *stunEndpoint, clientAddress *net.UDPAddr, response []byte) error {
	if endpoint.isLocal() {
		_, err := endpoint.conn.WriteToUDP(response, clientAddress)
		return err
	}
	if s.control == nil {
		return errSTUNControlUnavailable
	}
	return s.control.send(stunControlCommand{
		endpoint:      endpoint.id,
		clientAddress: cloneUDPAddress(clientAddress),
		expiresAt:     time.Now().Add(stunControlResponseTTL),
		response:      append([]byte(nil), response...),
	})
}

func (s *udpControlServer) handleSTUNControlCommand(command stunControlCommand) {
	endpoint := s.endpointByID[command.endpoint]
	if endpoint == nil || !endpoint.isLocal() {
		serverLog.warning("STUN control requested non-local endpoint %s", command.endpoint)
		return
	}
	if _, err := endpoint.conn.WriteToUDP(command.response, command.clientAddress); err != nil {
		serverLog.warning("STUN control response failed endpoint=%s client=%s: %v", endpoint.id, command.clientAddress, err)
		return
	}
	transactionID := command.response[4:20]
	serverLog.info("STUN control response sent endpoint=%s client=%s transaction=%x bytes=%d",
		endpoint.id, command.clientAddress, transactionID, len(command.response))
	serverLog.debugf("STUN control response endpoint=%s client=%s bytes=%d", endpoint.id, command.clientAddress, len(command.response))
}

func stunChangeRequest(request []byte) (changeIP, changePort bool) {
	if len(request) < 20 {
		return false, false
	}
	end := 20 + int(binary.BigEndian.Uint16(request[2:4]))
	if end > len(request) {
		return false, false
	}
	for offset := 20; offset+4 <= end; {
		kind := binary.BigEndian.Uint16(request[offset : offset+2])
		size := int(binary.BigEndian.Uint16(request[offset+2 : offset+4]))
		valueStart := offset + 4
		valueEnd := valueStart + size
		paddedEnd := valueStart + ((size + 3) &^ 3)
		if valueEnd > end || paddedEnd > end {
			return false, false
		}
		if kind == 3 && size == 4 {
			flags := binary.BigEndian.Uint32(request[valueStart:valueEnd])
			return flags&0x04 != 0, flags&0x02 != 0
		}
		offset = paddedEnd
	}
	return false, false
}

func addressAttribute(kind uint16, ip net.IP, port int) []byte {
	value := make([]byte, 12)
	binary.BigEndian.PutUint16(value[0:2], kind)
	binary.BigEndian.PutUint16(value[2:4], 8)
	value[5] = 1
	binary.BigEndian.PutUint16(value[6:8], uint16(port))
	copy(value[8:12], ip.To4())
	return value
}
