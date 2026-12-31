# BOZ multiplayer server

## Two-VPS Docker deployment

Use this deployment when the primary server (`primary`) and secondary server
(`secondary`) each have one public IPv4. The primary server remains the only BOZ
auth/lobby/matchmaking server and the only address configured by clients. The
secondary server runs only the secondary pair of STUN sockets.
FRP carries the authenticated control connection needed for legacy RFC3489
change requests. Each Compose project uses a private bridge network namespace;
the BOZ server and its FRP sidecar share that namespace so TCP 3490 remains
loopback-only and is never published on the host.

On the **primary server**, create `.env` from the tracked template, fill it in,
and run:

```bash
cd tools/boz_multiplayer_server/primary
cp .env.example .env
docker compose up -d --build
```

On the **secondary server**, create `.env` from its tracked template, fill in the
secondary public IP, primary public IP, and the exact same `FRP_TOKEN`, then run:

```bash
cd tools/boz_multiplayer_server/secondary
cp .env.example .env
docker compose up -d --build
```

Keep `boz-online.xubi.org` pointed at the primary server. Clients keep using:

```ini
multiplayer_server=boz-online.xubi.org
```

Open TCP 80, 443 and 3074 and UDP 3478-3479 publicly on the primary server. Open TCP 7000
on the primary server only from the secondary server's public IP. Open UDP
3478-3479 publicly on the secondary server. Compose publishes exactly those
ports; it does not publish TCP 3490 or TCP 3074 on the secondary. FRP provides
the encrypted/token-authenticated tunnel, while the provider or host firewall
must restrict primary TCP 7000 to the secondary server's public IP.

The primary auth/lobby service starts even when the secondary VPS or FRP tunnel
is temporarily unavailable. FRP reconnects in the background; only RFC3489
responses that require the secondary public IP are unavailable during that
outage.

### Dashboard

The primary server also runs Caddy, which serves the public dashboard at
https://boz-online.xubi.org and gets its own certificate. The page is static. The
game server writes `status.json` every 15 seconds (`--status-file`), and the page
reloads it at the same interval. The file has the names and platforms of the
connected players and the open rooms, but no addresses or IDs. The game always
publishes one player per room and never updates it, so the guests come from the
join messages. See "Room Lifecycle" in `docs/multiplayer-protocol.md`.

A warning marks players whose game reports no version, because it lacks the
changes for online play between Vita, iOS and Android.

`robots.txt` keeps search engines out. Set `BOZ_DASHBOARD_ADDRESS` in `.env` to
use another domain. After a change to `dashboard/site`, only copy the files:
nothing has to be restarted.

## Docker deployment

On a Linux server, clone the repository and run:

```bash
cd tools/boz_multiplayer_server
docker compose up -d --build
docker compose logs -f
```

All bundled Compose deployments enable verbose protocol logging. Matchmaking
events also include stable user, connection, session, and host identifiers;
complete descriptors and message payloads; reservation lifecycle transitions;
failed-join reasons; and STUN transaction details. Authentication session keys
are logged intentionally so trusted operators can reconstruct and decrypt a
captured exchange.

The Docker `json-file` logger rotates at 100 MB and retains 10 files for each
BOZ or FRP container, for an approximate 1 GB maximum per container. These
files belong to the current container; archive them before recreating a
container when an investigation must survive a deployment.

The Compose service uses host networking so STUN sees the clients' real source
addresses and advertises a routable server address. Allow inbound TCP 3074 and
UDP 3478 in both the host firewall and the provider firewall.

For a single VPS that has two public IPv4 addresses, deploy the local two-IP
RFC3489 topology. It needs four STUN sockets: the primary IP on UDP 3478 and
3479, and the secondary IP on UDP 3478 and 3479. The client contacts only the
primary address configured in `multiplayer_server`; it learns the secondary IP
and port from STUN's `CHANGED-ADDRESS` attribute.

```bash
export BOZ_STUN_PRIMARY_IP=203.0.113.10
export BOZ_STUN_SECONDARY_IP=203.0.113.11
export BOZ_STUN_SECONDARY_PORT=3479
docker compose up -d --build
```

Open UDP 3478 and UDP 3479 on **both** public addresses. Do not use
`BOZ_STUN_SECONDARY_IP` with the default wildcard primary bind; Compose uses
`BOZ_STUN_PRIMARY_IP` to make the primary source address unambiguous. The
server implements BOZ's two RFC3489 change requests: `0x06` receives a reply
from the changed IP and port, while `0x02` receives a reply from the changed
port on the same IP.

Stop or update the service with:

```bash
docker compose down
git pull
docker compose up -d --build
```

The container runs as an unprivileged user with a read-only filesystem. Server
state is held in memory, so restarting the container removes active sessions and
rooms.

Configure clients with the server's public IPv4 address or a DNS-only hostname:

```ini
multiplayer_server=203.0.113.10
```

## Direct deployment

Build and start the server:

```bash
cd tools/boz_multiplayer_server
go build -o boz-multiplayer-server .
./boz-multiplayer-server
```

Run the tests with `go test ./...`.

For Vita3K, add this to `ux0:data/boz/config.txt`:

```ini
multiplayer_server=127.0.0.1
```

For a physical Vita, use the computer's LAN IPv4 address instead:

```ini
multiplayer_server=192.168.1.10
```

Start the server with `--bind 0.0.0.0` for a single-address physical-Vita
deployment. The default loopback bind is intended for Vita3K. For the native
two-address STUN classifier, bind to the primary public address and specify the
secondary IP:

```bash
./boz-multiplayer-server --bind 203.0.113.10 --stun-secondary-ip 203.0.113.11 --stun-secondary-port 3479
```

The server listens on TCP 3074 for auth/lobby traffic and UDP 3478 for STUN.
For a distributed primary or secondary behind a bridge or other address
translation layer, use `--bind 0.0.0.0 --stun-public-ip <public-ip>`. The bind
address selects the local interfaces, while the public address is written into
STUN `SOURCE-ADDRESS` and `CHANGED-ADDRESS` attributes. The two-VPS Compose
projects configure this automatically.
When `--stun-secondary-ip` is set, it also binds UDP 3479 on both public IPs to
provide BOZ's required RFC3489 source-IP/source-port tests. The secondary port is
learned dynamically through `CHANGED-ADDRESS`; it is not a client configuration
setting. Without the secondary IP, legacy direct STUN still works but cannot
reliably classify symmetric NAT mapping.
The server implements BOZ's legacy STUN dialect itself; do not run a separate
STUN service on UDP 3478.
`--fixture-clones 1` duplicates the first published descriptor for matchmaking
UI tests. `--fixture-peer-port 50322` instead joins each published room with a
UDP fixture that completes IwNetwork endpoint discovery and acknowledges
reliable packets. Use `--fixture-peer-host` to override the address announced by
the fixture; a wildcard bind otherwise advertises the machine's routed address.

Concurrent Vita3K instances share the Windows UDP namespace. Set a distinct
`multiplayer_port_offset` in each secondary instance's `config.txt` (for example,
`multiplayer_port_offset=100`) to prevent their fixed BOZ port choices from
colliding. Only the port changes; sockets retain BOZ's original bind address so
the announced LAN endpoint remains reachable. The option defaults to zero and
is not needed on separate devices.
