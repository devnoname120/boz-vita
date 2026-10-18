# Secondary Server

This secondary server runs only the secondary pair of STUN sockets and FRP's
client side. It does not run BOZ authentication, lobbies, matchmaking, or rooms.

1. Run `cp .env.example .env`.
2. Fill in `.env`.
3. Use the exact `FRP_TOKEN` from `../primary/.env`.
4. Run `docker compose up -d --build`.

Set `BOZ_SECONDARY_PUBLIC_IP`, `BOZ_PRIMARY_PUBLIC_IP`, and `FRP_TOKEN` in
`.env`.

Open UDP 3478-3479 publicly. No TCP port needs to be open publicly on the
secondary server. Compose uses bridge networking and publishes only those two
UDP ports. FRPC connects outbound to the primary server's TCP 7000; BOZ and
FRPC share a private network namespace where the control listener remains
restricted to `127.0.0.1:3490`.
