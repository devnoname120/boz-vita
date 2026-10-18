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
mode, rooms reporting a full roster, and the requester's own room; descriptor
fields are otherwise preserved unchanged.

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
`7`, followed by sender ID, sender name, recipient ID, and the unchanged blob.
`IwDemonware_onGlobalInstantMessage` parses the announcement and starts the direct
peer connection.

The native client can repeat this find-and-announce sequence when the direct
join does not complete. After delivering a kind-`C` announcement, the local
server temporarily excludes that same room from the same guest's next searches.
Recent announcements are also counted against the room's advertised guest
capacity. This lets the client try another compatible room, or publish its own
room when no candidate remains, instead of repeatedly selecting one unreachable
or effectively full host.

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

## Relevant IDA Names

The database includes names and comments for the authentication ticket parser,
lobby frame reader/decryptor, remote-task reply parser, matchmaking task methods,
`BOZMatchMakingInfo_serialize`, `BOZMatchMakingInfo_deserialize`, STUN session
state machine, and `CIwNetworkSocketStun` reliable UDP send/receive paths.
