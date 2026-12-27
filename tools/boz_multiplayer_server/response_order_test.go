package main

import (
	"bytes"
	"testing"
	"time"
)

// gameChoice mirrors the client: it swaps the first and last result, shuffles
// those in between, and attempts the first one.
func gameChoice(sessions []*publishedSession) *publishedSession {
	if len(sessions) == 0 {
		return nil
	}
	return sessions[len(sessions)-1]
}

func TestGameAttemptsBestRoomFirst(t *testing.T) {
	f := newUnreliableHostFixture(t)
	f.failJoin()
	f.failJoin()
	f.publish(t, f.easy)
	other, _ := f.state.createIdentity(102)
	markTestLobbiesActive(f.state, other)
	f.publish(t, other)
	all := f.criteria
	all.limit = 50
	response := inResponseOrder(f.state.findSessionsFor(f.guest(), all))
	if len(response) != 3 {
		t.Fatalf("%d rooms offered, want all 3", len(response))
	}
	if gameChoice(response).owner != f.easy.principal || response[0].owner != f.hard.principal {
		t.Error("the best room is not last, or the hard to reach one is not first")
	}
	if len(inResponseOrder(nil)) != 0 {
		t.Error("empty response")
	}
}

func TestResponseLimitKeepsBestRooms(t *testing.T) {
	f := newUnreliableHostFixture(t)
	f.failJoin()
	f.failJoin()
	f.publish(t, f.easy)
	response := inResponseOrder(f.state.findSessionsFor(f.guest(), f.criteria))
	if len(response) != 1 || response[0].owner != f.easy.principal {
		t.Error("the limit dropped the best room")
	}
}

func TestFailedJoinIsBlamedOnTheRoomThatWasTried(t *testing.T) {
	f := newUnreliableHostFixture(t)
	easyID := f.publish(t, f.easy)
	hardID := []byte(f.state.sessionOrder[0])
	all := f.criteria
	all.limit = 50
	guest := f.guest()
	if sessions := f.state.findSessionsFor(guest, all); !bytes.Equal(sessions[0].sessionID, hardID) {
		t.Fatal("unexpected best room")
	}
	f.state.recordJoinAttempt(string(easyID), guest) // a modded client picks another room
	f.now = f.now.Add(2 * time.Second)
	f.state.findSessionsFor(guest, all)
	if len(f.easy.principal.failedGuests) != 1 || len(f.hard.principal.failedGuests) != 0 {
		t.Errorf("failures: tried room %d, offered room %d", len(f.easy.principal.failedGuests), len(f.hard.principal.failedGuests))
	}
	other := f.guest()
	f.state.findSessionsFor(other, all) // gives up without announcing a join
	f.now = f.now.Add(2 * time.Second)
	f.state.findSessionsFor(other, all)
	if len(f.hard.principal.failedGuests) != 1 {
		t.Error("an offer without an announcement no longer counts against the best room")
	}
}

func TestFindResponseSendsBestRoomLast(t *testing.T) {
	environment := newTestEnvironment(t)
	defer environment.close()
	sessionKey, _ := authenticateTestClient(t, environment, 0x0123456789ABCDEF)
	connection := openLobbyClient(t, environment, sessionKey)
	defer connection.Close()
	var want [][]byte
	for _, userID := range []uint64{100, 101, 102} {
		host, _ := environment.state.createIdentity(userID)
		markTestLobbiesActive(environment.state, host)
		sessionID, err := environment.state.createSession(host, matchmakingDescriptor{
			baseB: 4, gameA: 0x7c998956, gameB: 1, gameD: 0x7c998956, gameE: 1, playerID: userID,
		})
		if err != nil {
			t.Fatal(err)
		}
		want = append([][]byte{sessionID}, want...)
	}
	find := (&byteWriter{}).raw([]byte{matchmakingService}).uint8(matchmakingFind).uint32(1).uint32(0).uint32(50).uint32(0x7c998956).int32(1).bytes()
	encrypted, _ := encryptLobbyRequest(find, sessionKey, 0)
	if err := writeAll(connection, encrypted); err != nil {
		t.Fatal(err)
	}
	if _, err := readTestFrame(connection); err != nil { // connection ID
		t.Fatal(err)
	}
	reply, err := readTestTaskReply(connection)
	if err != nil {
		t.Fatal(err)
	}
	if reply.count != 3 {
		t.Fatalf("%d results", reply.count)
	}
	for index := range want {
		_, _ = reply.reader.blob()
		sessionID, _ := reply.reader.blob()
		if !bytes.Equal(sessionID, want[index]) {
			t.Errorf("result %d is %x, want %x", index, sessionID, want[index])
		}
		for range [5]int{} {
			_, _ = reply.reader.uint32()
		}
		_, _ = reply.reader.uint64()
		_, _ = reply.reader.string()
		_, _ = reply.reader.uint32()
		_, _ = reply.reader.uint32()
		_, _ = reply.reader.int32()
	}
}
