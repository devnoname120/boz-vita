# BOZ Multiplayer Protocol

This document describes the BOZ 1.0.11 multiplayer client as recovered from
`boz.s3e.dec`. Names in this document match the names applied to the IDA database.

## Architecture

BOZ uses Demonware-style services for authentication and matchmaking, RFC3489
STUN for endpoint discovery, and Marmalade IwNetwork reliable UDP directly
between game peers.

| Service | Transport | Default endpoint |
| --- | --- | --- |
| Authentication | TCP | auth host, port 3074 |
| Lobby/matchmaking | TCP | lobby host, port 3074 |
| STUN | UDP | STUN host, port 3478 |
| Game peer | UDP | discovered local/public endpoint |

The port redirects the three retired service hostnames when `config.txt` contains
`multiplayer_server=<IPv4-or-hostname>`. BOZ still selects the original ports.
`multiplayer_nickname=<name>` replaces the `CIwNetworkLobby` identity serialized
in peer credentials. This makes the nickname visible in connected-player
rosters, including on unmodified clients, without changing the Demonware login,
ticket-derived player ID, or generated `GEN__<decimal-hash>` name in the
matchmaking room descriptor. An empty value preserves BOZ's generated player
name. The lobby name buffer is 32 bytes, so the config loader retains at most 31
nickname bytes plus the terminating null.

## s3e Network Contract

BOZ relies on Marmalade's asynchronous behavior, not only its socket calls. DNS
completion must be delivered from a later s3e pump; an inline callback is
overwritten by the caller's post-call state transition. Nonblocking TCP connect
returns `S3E_RESULT_ERROR` with `S3E_SOCKET_ERR_INPROGRESS`, then invokes its
completion callback from a later pump. Readable and writable callbacks are
one-shot and passing a null callback cancels an existing registration. Their
`systemData` value is the socket itself; an accept-ready callback instead receives
null system data, while connect completion receives a pointer to `s3eResult`.

All sockets are nonblocking. `S3E_SOCKET_MORE` is only a send-coalescing hint;
Android maps it to `MSG_MORE`, and it is not a receive peek operation. BOZ uses
TCP for auth/lobby and UDP for STUN plus direct peer traffic.

BOZ's Demonware socket adapter ignores the initial connect return value and
accepts only `S3E_SOCKET_ERR_WOULDBLOCK` or `S3E_SOCKET_ERR_INPROGRESS` before
arming its writable callback. The Vita layer therefore defers even an immediate
callback-based TCP success through the normal completion pump. A terminal
connect error must not also fire the writable callback, because BOZ treats that
callback as proof that the connection succeeded.

Marmalade accepts `S3E_SOCKET_UNSPEC` as the socket domain and normalizes it to
IPv4. BOZ's STUN and IwNetwork UDP paths rely on this by calling
`s3eSocketCreate(S3E_SOCKET_UDP, S3E_SOCKET_UNSPEC)`.

## Framing

TCP messages use a little-endian 32-bit body size followed by the body. Body kind
`0` is plaintext. Body kind `1` contains a little-endian packet counter followed
by 3DES-CBC ciphertext. Lobby IVs are the first eight bytes of Tiger-192 over the
little-endian packet counter.

A zero body size is a lobby heartbeat, represented by exactly four zero bytes.
The client sends one after 40 seconds without outbound traffic and expects the
same zero frame in reply. Any successful inbound receive refreshes a 120-second
watchdog.

The lobby socket has one pre-framing exception. `bdLobbyService_onConnect` first
sends two unframed little-endian words: protocol version `200` and the configured
message limit (`0xffff` in BOZ). It then sends a normal plaintext frame whose
139-byte payload starts with login message `7`, includes two bit-packed typed
`uint32` values, and includes 128 bytes copied from the authentication result.
The ticket begins at bit 83, not on a byte boundary, and five zero padding bits
finish the payload. This preface must be consumed separately; interpreting `200`
as a frame length consumes later traffic and permanently desynchronizes the TCP
stream.

The current generic-account flow leaves that 128-byte LSG ticket zeroed. The
server returns a provisional type-`4` connection ID immediately after validating
the login, then associates the socket with the correct auth session when the
first encrypted task proves possession of its session key. BOZ waits for the
connection ID before it sends that task, so delaying the ID until identity
association deadlocks the protocol.

Encrypted client plaintext starts with a four-byte HMAC, then the service byte
and typed task payload. The local server decrypts and parses client requests but
uses legal plaintext kind-0 replies. It verifies the truncated HMAC before an
incoming lobby socket is associated with an authenticated session key.

BOZ's typed byte buffer uses these tags:

| Tag | Value |
| --- | --- |
| 3 | `uint8` |
| 7 | `int32` |
| 8 | `uint32` |
| 10 | `uint64` |
| 16 | NUL-terminated string |
| 19 | blob followed by a typed `uint32` length |

## Authentication

Immediately after the auth TCP connection succeeds, BOZ sends four unframed
zero bytes. The framed auth request follows. This preamble is specific to the
authentication connection; the lobby connection uses the distinct version/limit
preface and plaintext login record described above.

The client sends request type `0` for account creation or `10` for login. Both
requests start with the same bit-packed client value and title ID. The next raw
64-bit field is the username-derived user ID for type `10`; BOZ passes no license
key for type `0`, so that request writes zero there and appends a 768-bit encrypted
username/password credential block. A
successful local reply uses type `17`, status `700`, a 32-bit seed, and a
128-byte ticket. The ticket carries title ID `18436`, user identity, expiry,
username, and the 24-byte 3DES lobby key.

The login request is an LSB-first bit buffer: request type `10` (8 bits), one
raw true bit, typed `uint32` client value, typed `uint32` title ID, then the raw
64-bit user ID. A type tag occupies five bits and `uint32` data occupies 32
bits, so the user ID begins at bit 83 rather than at a byte boundary. The local
server decodes this field and returns it in the ticket.

The legacy user ID is the little-endian value of the first eight bytes of
Tiger-192 over the lowercase username. BOZ computes the same value when it
addresses the owner selected from a room result. Room publication copies the
original login name and the ticket user ID into the descriptor; these values
must therefore remain consistent for global-message routing.

BOZ's release config selects `GAME/OnlineAccount=GC`, which routes startup
through the Android Google Play sign-in backend before Demonware login. The port
overrides that setting to `GENERIC`, selecting BOZ's built-in device-account
backend because Google Play Services is unavailable on Vita. This backend hashes
`s3eDeviceGetString(S3E_DEVICE_UNIQUE_ID)` and formats the login as
`GEN__<decimal-hash>`. The Vita compatibility layer keeps a random 128-bit
installation ID in `data/device-id.bin`; returning an empty string would collapse
every installation to the same `GEN__5381` login.

## Lobby Tasks

Lobby message type `4` provides a typed `uint64` LSG connection ID. Message type
`1` completes a remote task:

```text
typed uint64 transaction_id
typed uint32 status
typed uint8 accepted
typed uint32 result_count
[typed uint32 total_result_count, serialized results...]
```

Status zero is success and status `200` means asynchronous pending.

The server assigns transaction IDs. BOZ matches each ordinary reply to the head
of its pending-task FIFO, stores the returned ID in that task, and uses it only to
associate a later asynchronous push result if status `200` was returned.

The initial multiplayer flow also requests title-utilities service `12`, task
`6`; its single result is a typed `uint32` Unix timestamp. Event-log service
`67`, task `2` uploads a typed blob followed by a typed `uint32` event type and
expects no result objects. BOZ links additional stats, key-archive, content, and
link-code tasks, but they are not required for the basic publish/find/join path.
The local server completes unknown tasks successfully with no results so optional
no-data paths can finish.

## Matchmaking

Service `21` has the tasks used by BOZ:

| Task | Operation |
| --- | --- |
| 1 | Publish session |
| 2 | Update session |
| 3 | Delete session |
| 5 | Find sessions |

A published descriptor contains a common-address blob, two base values, two game
values, player ID, player name, and three more game values. Search results insert
an eight-byte session-ID blob and one server field after the common address. A
normal BOZ find request adds the selected map hash and mode after its result
limit. The local server uses those fields to exclude rooms for another map or
mode, rooms reporting a full roster, and the requester's own room. It converts
the common address for guests of another release (see "iOS Interoperability");
other descriptor fields are preserved unchanged.

The local server also removes sessions owned by a lobby connection when that
connection closes, so an emulator crash does not leave an unjoinable room in
subsequent searches. Publishing a replacement room also removes any older room
owned by the same player.

The plain lobby login carries the 128-byte ticket returned by authentication.
The server restores the ticket's user ID and 3DES session key before the first
encrypted task, so a valid reconnect does not depend on a still-resident copy of
the earlier authentication request.

Joining uses messaging service `6`, task `14`, rather than another matchmaking
task. The guest sends the host user ID and a blob containing its peer endpoint
announcement. The service acknowledges the guest's task and sends outer lobby
message type `2` to the host. Its payload starts with typed `uint32` push subtype
`7`, followed by sender ID, sender name, recipient ID, and the blob. The local
server changes the blob only to correct reversed iOS addresses.
`IwDemonware_onGlobalInstantMessage` parses the announcement and starts the direct
peer connection.

The native client can repeat this find-and-announce sequence when the direct
join does not complete. After delivering a kind-`C` announcement, the local
server temporarily excludes that same room from the same guest's next searches.
Recent announcements are also counted against the room's advertised guest
capacity. This lets the client try another compatible room, or publish its own
room when no candidate remains, instead of repeatedly selecting one unreachable
or effectively full host.

The client (`0x4A018F04`; iOS `0x4A1DA088`) keeps at most 50 search results, swaps
the first and last one, and shuffles those in between. It then attempts only the
first room of that order, without comparing them, for two seconds, and searches
again until eight seconds have passed. The local server therefore returns the
best room last. Clients that choose differently still get every room, and a
failed join counts against the room named in the announcement.

The client does not check the map of a room. A map vote searches for any map, and
mods of the Android release host maps that other clients cannot load. The Vita port
therefore removes rooms from the results (`0x4A017C48`) unless their map is Kino,
Ascension, Call of the Dead, Dead Ops or the vote room, waiting or started (see "Room
labels"). The local server hides them from Vita revision 1, which does not do this yet
(`canLoadMap` in `client.go`).

The announcement is ASCII:

```text
<kind><public-ip>:<public-port>#<private-ip>:<private-port>?<aux-port>
```

BOZ emits kind `C` while joining. The receiving client parses both addresses and
requires the auxiliary-port field to be present, although the observed kind-`C`
handler constructs its peer endpoint from the two address/port pairs.

`CGameNetwork_startRoomSearch` submits the game name `blackops`, minimum two and
maximum four players, GUI enabled, STUN enabled, and protocol version `1.2.0`.

## STUN And Peer Traffic

The STUN implementation emits RFC3489 binding requests and parses MAPPED-ADDRESS,
SOURCE-ADDRESS, CHANGED-ADDRESS, and optional XOR-MAPPED-ADDRESS attributes. The
local service returns a binding success with mapped/source/changed addresses.

After matchmaking, clients communicate directly. IwNetwork's reliable UDP data
header is 11 bytes: flags, network-order acknowledgement sequence, network-order
transmit sequence, network-order payload length, then payload and a four-byte
little-endian checksum. The checksum adds each complete little-endian 32-bit
word modulo `2^32`, adds any trailing bytes individually, then XORs the result
with `0x04C11DB7`. The central server does not see these packets.

Before reliable traffic, an outbound socket repeatedly sends a 12-byte endpoint
probe. Its wire layout is the four-byte word `0x5A484301` (bytes `01 43 48 5A`),
a four-byte socket token, and the sender's packed endpoint. The peer replies with
the four-byte word `0x58484B01` (bytes `01 4B 48 58`). These constants live in
runtime-initialized globals at `0x4A45EB80` and `0x4A45EB84`; their values were
confirmed from a running client rather than inferred from the zero-filled image.

Reliable packets are prefixed with the sender's four-byte socket token. Data
flags are `0x02`, or `0x06` when piggybacking an acknowledgement. Standalone ACK
and NACK packets use flags `0x04` and `0x08` and place the sequence in the first
network-order sequence field. Flag `0x10` disconnects the peer.

The local test suite exercises auth, encrypted lobby requests, server time,
matchmaking, global-message delivery, and STUN over sockets. Its concurrent test
authenticates two clients with different session keys, verifies shared session
state, and confirms that a join announcement sent by one lobby connection is
delivered as a push to the other. The fixture-peer test also performs the real
endpoint probe and acknowledges a checksummed reliable packet over UDP.

The end-to-end Vita3K validation used two isolated profiles with BOZ's fixed UDP
ports `50117`, `50118`, and `50122` on the host and an offset set on the guest,
producing `50217`, `50218`, and `50222`. The clients joined the same lobby,
entered Kino, and exchanged direct reliable UDP.

## Room Lifecycle

Traced in Android 1.0.11 (addresses below) and checked against three days of
server logs: 1,483 published rooms and 846 join messages. iOS 1.3.5 uses the same
label rule (`0x1001D1BBC` in the arm64 binary) and join timeout.

### Connection

The game logs in when the player opens the multiplayer screen (`0x4A188D7C`), or
from Google Play and Game Center sign-in callbacks. Nothing closes the connection
when the player leaves that screen or starts a solo game, which only selects the
`Loopback` network (`0x4A2107F4`). `CGame` updates the online service in every
frame of every state (`0x4A18CF80`), and loading screens do so as well. A player
that never opens the multiplayer screen is therefore not connected, and one that
did stays connected until the game exits, is suspended or loses its network. The
game sends a heartbeat after 40 seconds without data and gives up after 120
seconds without an answer. Searching and publishing reconnect.

### Room labels

The map hash of a room is `HashString_Djb2Lowercase` (`0x4A24BA2C`) of a label,
which is not always a map:

| Label | Meaning |
| --- | --- |
| `kino`, `ascension`, `callofthedead`, `deadops`, `proto` | Waiting room for that map |
| `vote_room` | Waiting room where the players vote on the map |
| empty (`00001505`) | Waiting vote room that a guest took over |
| `s_` and one of the above | Started match, or a waiting room that "Reconnect" opened |

Every player adds the `s_` when the match starts (`0x4A18FE44`), so a guest that
takes over publishes it too. `s_` alone is a match that a guest of a vote room took
over. The label never changes again: after a map vote at the end of a match, the
next match keeps it, even on another map.

The game always publishes four slots, one player and state 1 (`0x4A019B76`), and
never updates a room. The number of players, their names and the current map of a
voted match are not available to the server.

### Searching and joining

A map search looks for the map's label, a map vote for the empty label, which
matches every room. The game searches once per second and tries one room at a time
for two seconds (`0x4A186A9C`). After eight seconds it publishes its own room
(`0x4A186B64`), without another search if the last join has just failed. Publishing
waits for STUN, which can take several more seconds.

A successful join is silent. A slow one can still succeed after the game has
searched again, also without a message. In the logs, 63% of the joins failed.

### Reconnecting

"Reconnect" searches for the saved `s_` label. It first checks whether there is such
a room (`0x4A18E8F4`), which only takes one result. The check has a bug: it queues
one search per frame until the first result arrives, or for five seconds if there is
none. That is usually 300 searches, which can take more than a minute to finish and
delay everything else that the player does. The game then searches once per second
as usual, and publishes a waiting room with that label after eight seconds. The
search right before it distinguishes that room from a match.

A player saves its own label (`0x4A18FE44`), not the one of its host. A guest that
joined through a map vote searched for the empty label, so it looks for `s_`, but
its host's match is `s_vote_room` or `s_kino`. If that guest takes over, the previous
host does not find the match either.

The local server handles these searches separately (`reconnect.go`):

- It compares them with the label that the host published. For other searches it
  gives a started match the map of its lobby.
- It also finds the match that the player was in under another label, and offers it
  first. Then come other started matches, and then waiting rooms.
- A repeated search does not mean that a join failed, unless the player announced
  one. A match that the player failed to join comes last instead of being hidden.
- Vita revisions before 3 get the label without the `s_`, because they skip rooms
  with labels that they do not know. The game itself does not read the label.

### Starting, hosting and leaving

- The countdown needs two players. It takes 20 seconds, starts again when somebody
  joins or leaves, and shortens to 5 seconds with four players. In the logs, 10 of 85
  started lobbies had no join message; the reason is not known.
- The host removes its room when the match starts and publishes the `s_` label when
  every player has loaded, typically 6 seconds later and up to 52. Dead Ops repeats
  this for every level.
- The players are ordered by when they joined. If the host leaves, the next one
  becomes the host and publishes the room (`0x4A18FAD8`), in lobbies and in matches.
  If only one player loses the host, both publish a room.
- A host removes its room when it leaves. A guest that leaves sends nothing.
- Suspending the game leaves a lobby, and a match after two seconds.

## iOS Interoperability

iOS 1.3.5 (`com.activision.callofduty.blackopszombies`) uses the same Demonware
hosts, title ID `18436`, protocol version `1.2.0`, matchmaking descriptor, join
announcement, endpoint probe, reliable UDP framing, event-name hashes, and
replicated property tables as Android 1.0.11. Stock iOS finds players through
Apple Game Center (`MatchmakingSearchAndPublishMode=0`), so the two never met in
the original service. Neither client reports its platform to the server.

iOS was made IPv6-capable, which changed three encodings:

| Data | Android and Vita | iOS |
| --- | --- | --- |
| Host address blob | 37 bytes: six `{u32 ip, u16 port}`, NAT type | 115 bytes: six `{u8 is_ipv4, u8 address[16], u16 port}`, NAT type |
| Peer endpoint tags | 1 STUN IPv4, 2 IPv4, 3 Game Center | 1 STUN IPv4, 2 STUN IPv6, 3 IPv4, 4 IPv6, 5 Game Center |
| Replicated vector length | four bytes | eight bytes written, four read (64-bit `size_t`) |

The address blob breaks joining in both directions. Address record zero is the
host's private address and record five its public address; readers use fixed
offsets and ignore the size. A guest uses the private address only when its own
public IP equals the host's.

`boz_multiplayer_crossplay.c` therefore publishes a 115-byte blob containing the
public address at both offsets (`0x1E` and `0x5F`). The private address overlaps
at offset zero, so `multiplayer_same_wifi_guests` selects its format (iOS by
default), and a copy
follows the `BZV1` marker at `0x40` for updated Vita guests. Received iOS blobs
are converted to the Android layout. Online, a tag 2 endpoint is sent as a tag 1
pair with two equal halves, which every release parses, and tag 3 is read as
IPv4. Vector lengths are corrected on receipt.

iOS hosts have two defects that stop guests on the same network:

- iOS learns its private address by connecting a UDP socket to
  `dnsr4.sbcglobal.net` (Android uses the literal `99.99.99.99`). That name no
  longer resolves, and an iPhone was seen publishing `127.0.0.1:50117`. Every
  release uses port 50117 by default, so a guest then connects to itself.
- An iOS host never probes the guest. Its announcement parser (`0x4A1D7FF4`)
  expects `s3eInetPton` to return an address size of 4 for IPv4, but the iOS
  implementation returns 16, so the guest's address is taken for IPv6.

A host still answers probes from unknown addresses. When the published private
address is unspecified or loopback, an updated Vita guest therefore sends its
probe to each address of its local /24 (four per receive poll, nearest first) and
adopts the one that answers from the published port. If another device on that
network is also running an online game on the same port, it can answer first. A
guest on another network depends on the iOS host's NAT accepting its probes.

iOS guests also announce their IPv4 addresses with the bytes reversed, so a host
cannot probe them first. The iOS defects can only be fixed in the iOS game: use
an address literal for the lookup, compare the parsed size with 16 at
`0x4A1D8050`, and swap the address before formatting it at `0x4A1D81D4` and
`0x4A1D8240`.

The iOS voice-chat event carries 52 bytes of addresses instead of 12. Android
releases misread them and send voice greetings to an unrelated address, so the
Vita consumes and ignores that event.

### Server translation

The original games do not report their platform, so the local server learns it from
the blob that a player publishes: 37 bytes is Android or an earlier Vita release, 115 is
iOS, and 115 with `BZV1` is an updated Vita. It stores the original blob and
converts it for each guest (`crossplay.go`):

- A guest known to read the published format gets the blob unchanged.
- A guest known to need the other format gets that format.
- An unknown guest gets a blob with the public address at both offsets. The
  private address uses the format that the guest's login report suggests, or the
  host's format, with a `BZV1` copy for updated Vitas. See "Client version".
  If the join fails and the guest shares the host's public address, the room is
  offered once more with the private address in the other format.

A reversed address in a join announcement is recognized by comparing it with the
address of the sender's lobby connection. It is corrected before delivery, which
also identifies the sender as iOS.

Android 1.0.11 announces a join without any address (`C#?0`). Every host ignores
such an announcement, so it never probes the guest, and the join only works when
the host's NAT accepts unknown peers. The server completes it (`announcement.go`)
with the address that the guest's game socket last used for STUN, and with the
private address of the guest's last room. When several players share a network,
or a guest on the host's network has no known private address, it stays blank.

The server also offers the rooms of a host last when at least two players failed
to join it within 30 minutes, unless a later guest appeared to get in.

### Client version

Every game uploads its usage statistics (`CMetricsManager`) once after login,
before its first search, with event-log service 67, task 2. They hold the device
ID, model, OS version, address and NAT type, store counters, and one 12-byte entry
per map and mode played. The original games use event type 2, and the size tells
them apart: 196 bytes plus the entries on Android, Vita and 32-bit iOS, and 216
bytes plus the entries on 64-bit iOS.

These fields tell Android from the Vita and from PortMaster handhelds
(`github.com/Producdevity/cod-boz-port`), which use the server too (`0x4A1B5EF0`):

| Offset | Value | Android | Vita | PortMaster |
|---|---|---|---|---|
| 0 | Unique device ID, as text | 16 hexadecimal digits | 32 hexadecimal digits | 32 hexadecimal digits |
| 44 | `HashString_Djb2Lowercase` of the model, such as `sm-s918b` | Set | -1 | 0 |
| 48 | OS version | API level in the upper 16 bits | -1 | 0 |

On iOS the OS version has the major version in the upper 16 bits, then the minor
and patch versions in one byte each. The server uses these fields to show the
platform of games that do not report it, and to tell PortMaster from Android.

Patched games put their version in the type instead (iOS `0x4A111148`, Android and
Vita `0x4A1B5CC8`), which only needs eight bits:

| Bits | Value |
|---|---|
| 6-7 | Platform: 1 Vita, 2 iOS, 3 Android or PortMaster |
| 0-5 | Online revision, from 1. Increased when the online behavior changes |

The server (`client.go`) stores the version and shows it in its log. It is not
authenticated, so use it only for compatibility. The dashboard marks games that
send their statistics without a version as outdated.

| Client | Revision | Changes |
|---|---|---|
| Vita | 1 | First version that reports itself |
| Vita | 2 | Skips rooms with maps that the port does not have |
| Vita | 3 | Does not skip started matches on the maps that it has |
| iOS | 1 | First version that reports itself |
| PortMaster | 1 | First version that reports itself |

### Dead Ops Arcade pickups

One peer announces that a player picked up an item (`SUBJECT_PICKED_UP`). In
Android 1.0.11 (`0x4A1510E8`) every peer announces its own player, and the host
ignores the other players. In iOS 1.3.5 (`0x4A085674`) only the host announces, for
every player. Nobody therefore announces the pickups of an iOS guest in an Android
or Vita game. The Vita port lets the host announce every player, and `boz-ios` lets
a guest announce its own player. Only the first announcement has an effect.

### iOS game changes

The server never sees peer traffic, so the remaining differences are fixed in the
iOS game by `boz-ios` (`tools/patch_multiplayer.py`). Besides the address defects
above, it sends four-byte vector lengths, sends IPv4 endpoints as a tag 1 pair,
reads tag 2 as IPv4, does not send the voice-chat event, and ignores a received
one. Peers running an older iOS build can still join and be joined.

Not covered: IPv6-only iOS peers, voice chat with iOS, and Wi-Fi mode, where
discovery on Vita does not use standard Bonjour.

## Relevant IDA Names

The database includes names and comments for the authentication ticket parser,
lobby frame reader/decryptor, remote-task reply parser, matchmaking task methods,
`BOZMatchMakingInfo_serialize`, `BOZMatchMakingInfo_deserialize`, STUN session
state machine, and `CIwNetworkSocketStun` reliable UDP send/receive paths.
