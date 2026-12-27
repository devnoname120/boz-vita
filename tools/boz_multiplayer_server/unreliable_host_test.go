package main

import (
	"bytes"
	"testing"
	"time"
)

type unreliableHostFixture struct {
	state      *serverState
	now        time.Time
	hard, easy *identity
	nextGuest  uint64
	criteria   matchmakingFindCriteria
}

func newUnreliableHostFixture(t *testing.T) *unreliableHostFixture {
	t.Helper()
	f := &unreliableHostFixture{state: newServerState(0, nil), now: time.Date(2026, 12, 27, 12, 0, 0, 0, time.UTC), nextGuest: 200}
	f.state.now = func() time.Time { return f.now }
	f.hard, _ = f.state.createIdentity(100)
	f.easy, _ = f.state.createIdentity(101)
	markTestLobbiesActive(f.state, f.hard, f.easy)
	f.criteria = matchmakingFindCriteria{limit: 1, hasLimit: true, mapHash: 0x7c998956, hasMapHash: true, mode: 1, hasMode: true}
	f.publish(t, f.hard)
	return f
}

func (f *unreliableHostFixture) publish(t *testing.T, owner *identity) []byte {
	t.Helper()
	sessionID, err := f.state.createSession(owner, matchmakingDescriptor{
		baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 1, playerID: owner.userID,
	})
	if err != nil {
		t.Fatal(err)
	}
	return sessionID
}

func (f *unreliableHostFixture) search(guest *identity) *principal {
	if sessions := f.state.findSessionsFor(guest, f.criteria); len(sessions) != 0 {
		return sessions[0].owner
	}
	return nil
}

func (f *unreliableHostFixture) guest() *identity {
	guest, _ := f.state.createIdentity(f.nextGuest)
	f.nextGuest++
	return guest
}

func (f *unreliableHostFixture) failJoin() {
	guest := f.guest()
	f.search(guest)
	f.state.recordJoinAttempt(f.state.sessionOrder[0], guest)
	f.now = f.now.Add(2 * time.Second)
	f.search(guest)
}

func TestHostIsOfferedLastAfterTwoPlayersFailToJoin(t *testing.T) {
	f := newUnreliableHostFixture(t)
	f.failJoin()
	other, _ := f.state.createIdentity(102)
	markTestLobbiesActive(f.state, other)
	otherID := f.publish(t, other)
	if f.search(f.guest()) != f.hard.principal {
		t.Fatal("one failed player already moved the room")
	}
	f.state.deleteSession(other, otherID)
	f.failJoin()
	if f.search(f.guest()) != f.hard.principal {
		t.Fatal("the only room was hidden")
	}
	f.publish(t, f.easy)
	if f.search(f.guest()) != f.easy.principal {
		t.Fatal("hard to reach room was offered first")
	}
	all := f.criteria
	all.limit = 50
	if sessions := f.state.findSessionsFor(f.guest(), all); len(sessions) != 2 || sessions[1].owner != f.hard.principal {
		t.Fatalf("hard to reach room was not listed last: %d", len(sessions))
	}
}

func TestUnreliableHostIsRememberedWhenItReopensItsRoom(t *testing.T) {
	f := newUnreliableHostFixture(t)
	f.failJoin()
	hardID := f.publish(t, f.hard)
	f.failJoin()
	f.publish(t, f.hard)
	f.publish(t, f.easy)
	if bytes.Equal([]byte(f.state.sessionOrder[0]), hardID) {
		t.Fatal("room was not replaced")
	}
	if f.search(f.guest()) != f.easy.principal {
		t.Fatal("reopening the room cleared the failures")
	}
	f.now = f.now.Add(unreliableHostTTL + time.Second)
	if f.search(f.guest()) != f.hard.principal {
		t.Fatal("failures never expire")
	}
}

func TestSamePlayerFailingTwiceDoesNotMoveRoom(t *testing.T) {
	f := newUnreliableHostFixture(t)
	guest := f.guest()
	for attempt := 0; attempt < 2; attempt++ {
		if f.search(guest) != f.hard.principal {
			t.Fatalf("attempt %d: room missing", attempt)
		}
		f.now = f.now.Add(time.Second)
		f.search(guest)
		f.now = f.now.Add(failedJoinCooldown + time.Second)
	}
	f.publish(t, f.easy)
	if f.search(f.guest()) != f.hard.principal {
		t.Fatal("one player moved the room")
	}
}

func TestSuccessfulJoinClearsHostFailures(t *testing.T) {
	for name, succeed := range map[string]func(*unreliableHostFixture){
		"roster growth": func(f *unreliableHostFixture) {
			session := f.state.sessions[f.state.sessionOrder[0]]
			updated := session.descriptor
			updated.gameB = 2
			if err := f.state.updateSession(f.hard, session.sessionID, updated); err != nil {
				t.Fatal(err)
			}
		},
		"guest stays": func(f *unreliableHostFixture) {
			guest := f.guest()
			f.search(guest)
			f.state.recordJoinAttempt(f.state.sessionOrder[0], guest)
			f.now = f.now.Add(joinAttemptTTL + time.Second)
		},
	} {
		f := newUnreliableHostFixture(t)
		f.failJoin()
		f.failJoin()
		succeed(f)
		f.publish(t, f.easy)
		f.search(f.guest())
		if f.search(f.guest()) != f.hard.principal {
			t.Errorf("%s did not clear the failures", name)
		}
	}
}
