package main

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"time"
)

const statusInterval = 15 * time.Second

// The status file is public. Never add addresses, user IDs or session IDs.
type publicStatus struct {
	UpdatedAt       time.Time      `json:"updatedAt"`
	StartedAt       time.Time      `json:"startedAt"`
	IntervalSeconds int            `json:"intervalSeconds"`
	SecondaryOnline *bool          `json:"secondaryOnline,omitempty"`
	Players         []publicPlayer `json:"players"`
	Rooms           []publicRoom   `json:"rooms"`
}

type publicIdentity struct {
	Name     string `json:"name"`
	Platform string `json:"platform,omitempty"` // vita, ios or android
}

type publicPlayer struct {
	publicIdentity
	Activity string    `json:"activity"` // online, waiting or playing
	Since    time.Time `json:"since"`
}

type publicRoom struct {
	Host       publicIdentity   `json:"host"`
	Guests     []publicIdentity `json:"guests"`
	Map        string           `json:"map"`
	Players    int              `json:"players"`
	MaxPlayers int              `json:"maxPlayers"`
	InProgress bool             `json:"inProgress"`
	Since      time.Time        `json:"since"`
}

func (d matchmakingDescriptor) publicMapName() string {
	hash, ok := d.concreteMapHash()
	if !ok {
		return "Map vote"
	}
	if name, known := mapNames[hash]; known {
		return name
	}
	return fmt.Sprintf("Custom map (%08x)", hash)
}

func (c clientVersion) platformName() string {
	switch c.platform {
	case clientPlatformVita:
		return "vita"
	case clientPlatformIOS:
		return "ios"
	case clientPlatformAndroid:
		return "android"
	}
	return ""
}

// publicLocked prefers the name of the last published room. Until a player
// publishes one after a login, the server only knows a placeholder.
func (i *identity) publicLocked() publicIdentity {
	result := publicIdentity{Name: i.name()}
	if i.principal != nil {
		result.Platform = i.principal.client.platformName()
		if i.principal.playerName != "" {
			result.Name = i.principal.playerName
		}
	}
	return result
}

// notePublicRoomLocked updates what the public status shows about a host that
// publishes a room. previousHost is the host whose room it joined last, if it
// did not search again: when a host leaves, a guest takes over and publishes the
// same room.
func (s *serverState) notePublicRoomLocked(host, previousHost *principal, playerName string, inferredInProgress bool) {
	if playerName != "" {
		// The game leaves the player ID of the descriptor at zero, so do not
		// compare it with the user ID.
		host.playerName = playerName
	}
	host.inMatch = inferredInProgress || previousHost != nil && previousHost.inMatch
	if !inferredInProgress {
		for userID, current := range s.guestHosts {
			if current == host {
				delete(s.guestHosts, userID)
			}
		}
	}
	if previousHost == nil || previousHost == host || !previousHost.inMatch && s.hasSessionLocked(previousHost) {
		return
	}
	for userID, current := range s.guestHosts {
		if current == previousHost {
			s.guestHosts[userID] = host
		}
	}
}

func (s *serverState) hasSessionLocked(host *principal) bool {
	for _, session := range s.sessions {
		if session.owner == host {
			return true
		}
	}
	return false
}

func (s *serverState) publicStatus() publicStatus {
	s.mu.RLock()
	defer s.mu.RUnlock()
	result := publicStatus{
		UpdatedAt:       s.now().UTC(),
		IntervalSeconds: int(statusInterval / time.Second),
		Players:         []publicPlayer{},
		Rooms:           []publicRoom{},
	}
	activities := make(map[uint64]string)
	for _, sessionID := range s.sessionOrder {
		session := s.sessions[sessionID]
		if session == nil || session.owner == nil {
			continue
		}
		host := s.lobbyConnections[session.owner.userID]
		if host == nil {
			continue
		}
		inProgress := session.descriptor.inProgress() || session.owner.inMatch
		activity := "waiting"
		if inProgress {
			activity = "playing"
		}
		activities[session.owner.userID] = activity
		room := publicRoom{
			Host:       host.identity.publicLocked(),
			Guests:     []publicIdentity{},
			Map:        session.descriptor.publicMapName(),
			Players:    session.descriptor.reportedPlayers(),
			MaxPlayers: session.descriptor.maxPlayers(),
			InProgress: inProgress,
			Since:      session.publishedAt.UTC(),
		}
		for userID, guestHost := range s.guestHosts {
			guest := s.lobbyConnections[userID]
			if guestHost != session.owner || guest == nil {
				continue
			}
			activities[userID] = activity
			room.Guests = append(room.Guests, guest.identity.publicLocked())
		}
		sort.Slice(room.Guests, func(i, j int) bool { return room.Guests[i].Name < room.Guests[j].Name })
		// Hosts rarely report their guests.
		if players := 1 + len(room.Guests); players > room.Players {
			room.Players = players
		}
		if room.Players > room.MaxPlayers {
			room.Players = room.MaxPlayers
		}
		result.Rooms = append(result.Rooms, room)
	}
	for userID, registration := range s.lobbyConnections {
		player := publicPlayer{
			publicIdentity: registration.identity.publicLocked(),
			Activity:       "online",
			Since:          registration.connection.connectedAt.UTC(),
		}
		if activity, ok := activities[userID]; ok {
			player.Activity = activity
		}
		result.Players = append(result.Players, player)
	}
	sort.Slice(result.Players, func(i, j int) bool {
		left, right := result.Players[i], result.Players[j]
		if !left.Since.Equal(right.Since) {
			return left.Since.Before(right.Since)
		}
		return left.Name < right.Name
	})
	return result
}

// writeStatusFile replaces the file in one step, so that the web server never
// reads a partial one.
func writeStatusFile(path string, status publicStatus) error {
	contents, err := json.Marshal(status)
	if err != nil {
		return err
	}
	temporary, err := os.CreateTemp(filepath.Dir(path), ".status-*")
	if err != nil {
		return err
	}
	defer os.Remove(temporary.Name())
	_, err = temporary.Write(contents)
	if err == nil {
		err = temporary.Chmod(0o644)
	}
	if closeErr := temporary.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	return os.Rename(temporary.Name(), path)
}

func runStatusWriter(path string, state *serverState, control *stunControlPeer, stop <-chan struct{}) {
	startedAt := time.Now().UTC()
	ticker := time.NewTicker(statusInterval)
	defer ticker.Stop()
	for {
		status := state.publicStatus()
		status.StartedAt = startedAt
		if control != nil {
			connected := control.ready()
			status.SecondaryOnline = &connected
		}
		if err := writeStatusFile(path, status); err != nil {
			serverLog.warning("could not write the status file: %v", err)
		}
		select {
		case <-ticker.C:
		case <-stop:
			return
		}
	}
}
