# Primary Server

This primary server runs the complete BOZ auth/lobby/matchmaking server, its two
local STUN sockets, and FRP's server side.

1. Run `cp .env.example .env`.
2. Fill in `.env`.
3. Generate a token with `openssl rand -hex 32` and put it in `FRP_TOKEN`.
4. Put the exact same token in `../secondary/.env`.
5. Run `docker compose up -d --build`.

Set `BOZ_PRIMARY_PUBLIC_IP`, `BOZ_SECONDARY_PUBLIC_IP`, and `FRP_TOKEN` in
`.env`.

Open TCP 80, 443 and 3074 and UDP 3478-3479 publicly. Open TCP 7000 only from the secondary
server's public IPv4. Compose uses bridge networking and publishes only those
ports. Do not open TCP 3490; BOZ and FRPS share the same private network
namespace, and FRP binds the control endpoint only to `127.0.0.1` inside it.
