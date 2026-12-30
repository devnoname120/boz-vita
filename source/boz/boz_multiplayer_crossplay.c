#include "boz/boz_multiplayer_crossplay.h"
#include "boz/boz_multiplayer_trace.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>

#include <stdint.h>
#include <string.h>
#include <strings.h>

/* Wire compatibility with the iOS release of BOZ (1.3.5).
 *
 * iOS shares the title ID, protocol version, matchmaking descriptor, reliable
 * UDP transport and replicated property tables with Android 1.0.11, but it was
 * later made IPv6-capable, which changed how peer addresses are encoded. See
 * "iOS Interoperability" in docs/multiplayer-protocol.md. */

#define BOZ_MATCHMAKING_SET_HOST_ADDR_ADDR 0x4A010A64u
#define BOZ_ROOMS_FOUND_ADDR 0x4A017C48u
#define BOZ_ROOMS_FOUND_CONTINUE_ADDR 0x4A017C50u
#define BOZ_COMMON_ADDR_SERIALIZE_ADDR 0x4A00A80Cu
#define BOZ_MATCHMAKING_DESERIALIZE_TAIL_ADDR 0x4A010A10u
#define BOZ_NETWORK_ENDPOINT_SERIALIZE_ADDR 0x4A0CDEDCu
#define BOZ_NETWORK_ENDPOINT_WRITE_ADDR 0x4A0CB9B6u
#define BOZ_NETWORK_ENDPOINT_READ_ADDR 0x4A0CB638u
#define BOZ_NETWORK_ENDPOINT_EQUALS_ADDR 0x4A0CB4D8u
#define BOZ_STUN_SOCKET_FIND_ADDR 0x4A0D02B0u
#define BOZ_DEMONWARE_CONNECTION_GLOBAL_ADDR 0x4A42C178u
#define BOZ_VOICE_EVENT_SERIALIZE_ADDR 0x4A17F980u
#define BOZ_ROUTABLE_EVENT_SERIALIZE_ADDR 0x4A1BD18Cu
#define BOZ_NETWORK_BUFFER_SERIALIZE_U32_ADDR 0x4A0BDF0Cu
#define BOZ_NETWORK_BUFFER_SERIALIZE_U16_ADDR 0x4A17F970u
#define BOZ_NETWORK_BUFFER_READ_ADDR 0x4A0CB5D0u
#define BOZ_REFLECT_VECTOR_UINT_READ_ADDR 0x4A0B29A4u
#define BOZ_REFLECT_VECTOR_UINT_READ_CONTINUE_ADDR 0x4A0B29ACu
#define BOZ_REFLECT_VECTOR_BOOL_READ_ADDR 0x4A0B2C28u
#define BOZ_REFLECT_VECTOR_BOOL_READ_CONTINUE_ADDR 0x4A0B2C30u

/* bdMatchMakingInfo: host address blob and its length. */
#define BOZ_MATCHMAKING_HOST_ADDR_OFFSET 0x0Cu
#define BOZ_MATCHMAKING_HOST_ADDR_SIZE_OFFSET 0x10Cu
#define BOZ_MATCHMAKING_HOST_ADDR_CAPACITY 0xFFu
#define BOZ_MATCHMAKING_MAP_OFFSET 0x11Cu
#define BOZ_MATCHMAKING_INFO_SIZE 0x160u

/* Android bdCommonAddr: five local and one public {u32 ip, u16 port}, NAT type. */
#define BOZ_ANDROID_COMMON_ADDR_SIZE 0x25u
#define BOZ_ANDROID_PUBLIC_ADDR_OFFSET 0x1Eu
#define BOZ_ANDROID_NAT_TYPE_OFFSET 0x24u

/* iOS bdCommonAddr: the same list with {u8 is_ipv4, u8 address[16], u16 port}. */
#define BOZ_IOS_COMMON_ADDR_SIZE 0x73u
#define BOZ_IOS_PUBLIC_ADDR_OFFSET 0x5Fu
#define BOZ_IOS_NAT_TYPE_OFFSET 0x72u
#define BOZ_IOS_ADDR_PORT_OFFSET 0x11u

/* Both formats keep the host's private address at offset zero, so a combined
 * blob can only hold one of them there. Neither game reads this range; Vita
 * hosts repeat the private address in it for other updated Vita guests. */
#define BOZ_CROSSPLAY_MARKER_OFFSET 0x40u
#define BOZ_CROSSPLAY_PRIVATE_ADDR_OFFSET 0x44u

#define BOZ_ENDPOINT_PORT_OFFSET 0x04u
/* Set when the peer shares our public address, so its private one is used. */
#define BOZ_ENDPOINT_USES_PRIVATE_OFFSET 0x10u
#define BOZ_ENDPOINT_TYPE_OFFSET 0x104u
#define BOZ_ENDPOINT_SIZE 0x108u
#define BOZ_ENDPOINT_STUN 1u
#define BOZ_ENDPOINT_IPV4 2u
#define BOZ_ENDPOINT_WIRE_IPV4_SIZE 7u
/* iOS inserted an IPv6 STUN type, which renumbered the types after it. */
#define BOZ_IOS_ENDPOINT_TAG_IPV4 3u

/* CEventVoiceChatCTRL: public and private voice address of the sender. */
#define BOZ_EVENT_ID_OFFSET 0x04u
#define BOZ_VOICE_EVENT_PUBLIC_IP_OFFSET 0x18u
#define BOZ_VOICE_EVENT_PRIVATE_IP_OFFSET 0x1Cu
#define BOZ_VOICE_EVENT_PUBLIC_PORT_OFFSET 0x20u
#define BOZ_VOICE_EVENT_PRIVATE_PORT_OFFSET 0x22u
/* iOS sends two {u8 is_ipv6, u8 pad[3], u32 ipv4, u8 ipv6[16], u16 port}. */
#define BOZ_IOS_VOICE_ADDR_SIZE 0x1Au
#define BOZ_IOS_VOICE_ADDRS_SIZE (2u * BOZ_IOS_VOICE_ADDR_SIZE)

/* CIwNetworkSocketStun: peer endpoint, and whether this side opened it. */
#define BOZ_STUN_SOCKET_ENDPOINT_OFFSET 0x118u
#define BOZ_STUN_SOCKET_OUTGOING_OFFSET 0x22Bu
#define BOZ_STUN_SOCKET_STATE_CONNECTING 0u

/* First packet of a STUN connection: magic, connection token, own ports. */
#define BOZ_STUN_PROBE_MAGIC 0x5A484301u
#define BOZ_STUN_PROBE_SIZE 12u
#define BOZ_STUN_PROBE_IDENTITY_SIZE 8u

/* Pace of the search for an iOS host: a /24 takes about two seconds. */
#define BOZ_HOST_SEARCH_BATCH 4u
#define BOZ_HOST_SEARCH_INTERVAL_US 16000u
#define BOZ_HOST_SEARCH_MAX_DISTANCE 254u

typedef struct BozHostSearch {
  int active;
  int fd;
  uint16_t port_be;
  uint32_t local_addr;
  uint32_t netmask;
  uint32_t step;
  uint64_t last_batch_us;
  uint8_t probe[BOZ_STUN_PROBE_SIZE];
} BozHostSearch;

typedef struct BozStunSocketEntry {
  uint8_t *socket;
  uint32_t state;
  int32_t timeout;
} BozStunSocketEntry;

typedef struct BozStunSocketManager {
  void *vtable;
  void *stun_session;
  BozStunSocketEntry *entries;
  uint32_t count;
} BozStunSocketManager;

typedef struct BozNetworkBuffer {
  void *vtable;
  uint32_t readable;
  uint32_t capacity;
  uint32_t writable;
  uint8_t *base;
  uint32_t owns_base;
  uint8_t *read_cursor;
  uint8_t *write_cursor;
  uint8_t is_writing;
} BozNetworkBuffer;

typedef struct BozReflectPropertySpec {
  void *vtable;
  void *reflect_class;
  const char *name;
  uint32_t name_hash;
  uint32_t flags;
  uint32_t offset;
  uint32_t count;
} BozReflectPropertySpec;

typedef int (*BozCommonAddrSerializeFn)(void *common_addr, uint8_t *blob);
typedef int (*BozNetworkEndpointFn)(void *buffer, void *endpoint);
typedef void (*BozEventSerializeFn)(void *event, BozNetworkBuffer *buffer);
typedef int (*BozNetworkBufferSerializeFn)(BozNetworkBuffer *buffer, void *value);
typedef int (*BozNetworkBufferReadFn)(BozNetworkBuffer *buffer, void *target, uint32_t size);
typedef int (*BozNetworkEndpointEqualsFn)(const void *left, const void *right);

static const uint8_t crossplay_marker[4] = {'B', 'Z', 'V', '1'};

static int ios_private_addr_enabled = 1;
static int crossplay_patches_installed;
static BozHostSearch host_search;

static BozCommonAddrSerializeFn common_addr_serialize;
static BozNetworkEndpointFn network_endpoint_write;
static BozNetworkEndpointFn network_endpoint_read;
static BozNetworkEndpointEqualsFn network_endpoint_equals;
static BozEventSerializeFn routable_event_serialize;
static BozNetworkBufferSerializeFn network_buffer_serialize_u32;
static BozNetworkBufferSerializeFn network_buffer_serialize_u16;
static BozNetworkBufferReadFn network_buffer_read;
static void *const *demonware_connection_global;
static uintptr_t vector_uint_read_continue __attribute__((used));
static uintptr_t vector_bool_read_continue __attribute__((used));

void boz_multiplayer_crossplay_reset_config(void) {
  ios_private_addr_enabled = 1;
}

int boz_multiplayer_crossplay_parse_config_entry(const char *key, const char *value_text) {
  if (!key || strcasecmp(key, "multiplayer_same_wifi_guests") != 0) {
    return 0;
  }

  ios_private_addr_enabled = !value_text || strcasecmp(value_text, "legacy") != 0;
  return 1;
}

static void write_ios_ipv4_addr(uint8_t *target, const uint8_t *android_addr) {
  memset(target, 0, BOZ_IOS_ADDR_PORT_OFFSET);
  target[0] = 1u;
  memcpy(target + 1, android_addr, 4);
  memcpy(target + BOZ_IOS_ADDR_PORT_OFFSET, android_addr + 4, 2);
}

/* Converts one iOS address record. IPv6 has no equivalent in this build. */
static int read_ios_ipv4_addr(uint8_t *android_addr, const uint8_t *source) {
  if (source[0] != 1u) {
    return 0;
  }
  memcpy(android_addr, source + 1, 4);
  memcpy(android_addr + 4, source + BOZ_IOS_ADDR_PORT_OFFSET, 2);
  return 1;
}

/* Replaces bdMatchMakingInfo::setHostAddr. Android readers use only bytes
 * 0x00-0x05 and 0x1E-0x23, iOS readers 0x00-0x12 and 0x5F-0x71, and neither
 * checks the size, so one blob carries the public address for both. */
static void set_host_addr_hook(uint8_t *info, void *const *common_addr_ref) {
  uint8_t *blob = info + BOZ_MATCHMAKING_HOST_ADDR_OFFSET;
  memset(blob, 0, BOZ_MATCHMAKING_HOST_ADDR_CAPACITY);
  *(uint32_t *)(info + BOZ_MATCHMAKING_HOST_ADDR_SIZE_OFFSET) = 0u;
  if (!*common_addr_ref) {
    return;
  }

  uint8_t android[BOZ_ANDROID_COMMON_ADDR_SIZE];
  memset(android, 0, sizeof(android));
  common_addr_serialize(*common_addr_ref, android);

  if (ios_private_addr_enabled) {
    write_ios_ipv4_addr(blob, android);
  } else {
    memcpy(blob, android, 6);
  }
  memcpy(blob + BOZ_ANDROID_PUBLIC_ADDR_OFFSET, android + BOZ_ANDROID_PUBLIC_ADDR_OFFSET, 6);
  blob[BOZ_ANDROID_NAT_TYPE_OFFSET] = android[BOZ_ANDROID_NAT_TYPE_OFFSET];
  memcpy(blob + BOZ_CROSSPLAY_MARKER_OFFSET, crossplay_marker, sizeof(crossplay_marker));
  memcpy(blob + BOZ_CROSSPLAY_PRIVATE_ADDR_OFFSET, android, 6);
  write_ios_ipv4_addr(blob + BOZ_IOS_PUBLIC_ADDR_OFFSET, android + BOZ_ANDROID_PUBLIC_ADDR_OFFSET);
  blob[BOZ_IOS_NAT_TYPE_OFFSET] = android[BOZ_ANDROID_NAT_TYPE_OFFSET];
  *(uint32_t *)(info + BOZ_MATCHMAKING_HOST_ADDR_SIZE_OFFSET) = BOZ_IOS_COMMON_ADDR_SIZE;
}

/* Rewrites a received iOS-sized blob to the layout this build reads. */
__attribute__((used, noinline)) static void normalize_host_addr(uint8_t *info) {
  uint32_t *size = (uint32_t *)(info + BOZ_MATCHMAKING_HOST_ADDR_SIZE_OFFSET);
  boz_multiplayer_trace_bytes("room host address", info + BOZ_MATCHMAKING_HOST_ADDR_OFFSET, *size <= BOZ_MATCHMAKING_HOST_ADDR_CAPACITY ? *size : 0u);
  if (*size != BOZ_IOS_COMMON_ADDR_SIZE) {
    return;
  }

  uint8_t *blob = info + BOZ_MATCHMAKING_HOST_ADDR_OFFSET;
  uint8_t android[BOZ_ANDROID_COMMON_ADDR_SIZE];
  uint8_t *public_addr = android + BOZ_ANDROID_PUBLIC_ADDR_OFFSET;
  memset(android, 0, sizeof(android));
  (void)read_ios_ipv4_addr(public_addr, blob + BOZ_IOS_PUBLIC_ADDR_OFFSET);
  if (memcmp(blob + BOZ_CROSSPLAY_MARKER_OFFSET, crossplay_marker, sizeof(crossplay_marker)) == 0) {
    memcpy(android, blob + BOZ_CROSSPLAY_PRIVATE_ADDR_OFFSET, 6);
  } else if (!read_ios_ipv4_addr(android, blob)) {
    /* Keep the port: the host is searched for on it. */
    memcpy(android + 4, blob + BOZ_IOS_ADDR_PORT_OFFSET, 2);
  }
  android[BOZ_ANDROID_NAT_TYPE_OFFSET] = blob[BOZ_IOS_NAT_TYPE_OFFSET];

  memset(blob, 0, BOZ_MATCHMAKING_HOST_ADDR_CAPACITY);
  memcpy(blob, android, sizeof(android));
  *size = sizeof(android);
}

__attribute__((naked)) static void matchmaking_deserialize_tail_hook(void) {
  __asm__ volatile("mov r0, r5\n"
                   "bl normalize_host_addr\n"
                   "mov r0, r4\n"
                   "add sp, sp, #0x24\n"
                   "pop {r4, r5, r6, r7, pc}\n");
}

/* djb2 hashes of the lowercase room labels. A started match has "s_" in front of
 * its label, and a guest of a map vote publishes an empty one when it takes over. */
static int is_installed_map(uint32_t label) {
  switch (label) {
  case 0x7C998956u: /* kino */
  case 0xEF3BE7A8u: /* ascension */
  case 0x220C2A65u: /* callofthedead */
  case 0x082C6625u: /* deadops */
  case 0xE7F7FF9Fu: /* vote_room: the players choose one of the above */
  case 0x00001505u: /* empty: the same */
  case 0x1B13D6C8u: /* s_kino */
  case 0x511A6C5Au: /* s_ascension */
  case 0xA421B817u: /* s_callofthedead */
  case 0xF6DE1657u: /* s_deadops */
  case 0x49D68451u: /* s_vote_room */
  case 0x00597977u: /* s_ */
    return 1;
  default:
    return 0;
  }
}

/* A map vote joins rooms of any map, and mods of the Android release host maps
 * that this port does not have. The game does not check: it would join, then
 * fail to load the map. Drop those rooms and keep the order of the others. */
__attribute__((used, noinline)) static uint32_t keep_rooms_with_installed_maps(uint8_t *rooms, uint32_t count) {
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; i++) {
    uint8_t *room = rooms + i * BOZ_MATCHMAKING_INFO_SIZE;
    uint32_t map;
    memcpy(&map, room + BOZ_MATCHMAKING_MAP_OFFSET, sizeof(map));
    if (!is_installed_map(map)) {
      boz_multiplayer_trace("skip room with unknown map %08x", (unsigned)map);
      continue;
    }
    if (kept != i) {
      memcpy(rooms + kept * BOZ_MATCHMAKING_INFO_SIZE, room, BOZ_MATCHMAKING_INFO_SIZE);
    }
    kept++;
  }
  return kept;
}

static uintptr_t rooms_found_continue __attribute__((used));

/* r0: matchmaking, r1: number of rooms, r2: rooms in the order they are tried. */
__attribute__((naked)) static void rooms_found_hook(void) {
  __asm__ volatile("push {r0, r2, r3, lr}\n"
                   "mov r0, r2\n"
                   "bl keep_rooms_with_installed_maps\n"
                   "mov r1, r0\n"
                   "pop.w {r0, r2, r3, lr}\n"
                   "push.w {r0, r1, r2, r4, r5, r6, r7, r8, r9, r10, r11, lr}\n"
                   "add.w r10, r0, #0x5B0\n"
                   "ldr r12, =rooms_found_continue\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* Replaces the direction dispatch in front of the endpoint reader and writer. */
static int network_endpoint_serialize_hook(BozNetworkBuffer *buffer, uint8_t *endpoint) {
  if (buffer->is_writing) {
    /* A peer whose NAT remapped its port is tracked by the single address its
     * packets came from. Tag 2 means IPv6 on iOS, but every release reads the
     * STUN pair the same way, so send the address as both halves of a pair. */
    if (*demonware_connection_global && *(const uint32_t *)(endpoint + BOZ_ENDPOINT_TYPE_OFFSET) == BOZ_ENDPOINT_IPV4) {
      uint32_t pair[BOZ_ENDPOINT_SIZE / sizeof(uint32_t)];
      memset(pair, 0, sizeof(pair));
      memcpy(pair, endpoint, 6);
      memcpy(pair + 2, endpoint, 6);
      pair[BOZ_ENDPOINT_TYPE_OFFSET / sizeof(uint32_t)] = BOZ_ENDPOINT_STUN;
      return network_endpoint_write(buffer, pair);
    }
    return network_endpoint_write(buffer, endpoint);
  }

  if (*demonware_connection_global && buffer->readable >= BOZ_ENDPOINT_WIRE_IPV4_SIZE && buffer->read_cursor[0] == BOZ_IOS_ENDPOINT_TAG_IPV4) {
    buffer->read_cursor[0] = BOZ_ENDPOINT_IPV4;
  }
  return network_endpoint_read(buffer, endpoint);
}

static int is_unusable_private_addr(uint32_t addr) {
  return addr == 0u || (addr >> 24) == 127u;
}

static int read_local_network(uint32_t *local_addr, uint32_t *netmask) {
  SceNetCtlInfo info;
  uint32_t value = 0u;
  /* Fails harmlessly when it is already initialized. */
  sceNetCtlInit();
  memset(&info, 0, sizeof(info));
  if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) < 0 || sceNetInetPton(SCE_NET_AF_INET, info.ip_address, &value) != 1 || value == 0u) {
    return 0;
  }
  *local_addr = __builtin_bswap32(value);

  memset(&info, 0, sizeof(info));
  if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_NETMASK, &info) < 0 || sceNetInetPton(SCE_NET_AF_INET, info.netmask, &value) != 1) {
    return 0;
  }
  *netmask = __builtin_bswap32(value);
  return 1;
}

/* iOS hosts give guests on the same network no usable address. They look up
 * their private address through dnsr4.sbcglobal.net, which no longer exists,
 * and publish an unspecified or loopback address instead. They also never probe
 * a guest first: s3eInetPton returns a sockaddr size where the game expects an
 * address size, so it takes the guest's announced IPv4 address for IPv6.
 *
 * A host does answer a probe from an unknown address. Send the game's own probe
 * to the hosts of the local /24, nearest first, instead of to that address.
 * stun_socket_find_hook then adopts the address that answers. */
int boz_multiplayer_crossplay_redirect_probe(int fd, const void *data, uint32_t size, uint32_t addr_be, uint16_t port_be) {
  uint32_t magic;
  if (!crossplay_patches_installed || !*demonware_connection_global || size != BOZ_STUN_PROBE_SIZE || !is_unusable_private_addr(__builtin_bswap32(addr_be))) {
    return 0;
  }
  memcpy(&magic, data, sizeof(magic));
  if (magic != BOZ_STUN_PROBE_MAGIC) {
    return 0;
  }

  /* The token is new for every join, so a search never outlives its own. */
  if (!host_search.active || host_search.fd != fd || host_search.port_be != port_be || memcmp(host_search.probe, data, BOZ_STUN_PROBE_IDENTITY_SIZE) != 0) {
    host_search.active = 0;
    if (!read_local_network(&host_search.local_addr, &host_search.netmask)) {
      return 1;
    }
    host_search.fd = fd;
    host_search.port_be = port_be;
    host_search.step = 0u;
    host_search.last_batch_us = 0u;
    host_search.active = 1;
    boz_multiplayer_trace("host search from %08x mask %08x port %u", (unsigned)host_search.local_addr, (unsigned)host_search.netmask, __builtin_bswap16(port_be));
  }
  memcpy(host_search.probe, data, sizeof(host_search.probe));
  return 1;
}

/* Called for every receive poll, so the search never delays a frame. */
void boz_multiplayer_crossplay_poll_host_search(int fd) {
  if (!host_search.active || host_search.fd != fd) {
    return;
  }
  const uint64_t now = sceKernelGetProcessTimeWide();
  if (host_search.last_batch_us != 0u && now - host_search.last_batch_us < BOZ_HOST_SEARCH_INTERVAL_US) {
    return;
  }
  host_search.last_batch_us = now;

  const uint32_t mask = host_search.netmask | 0xFFFFFF00u;
  const uint32_t local = host_search.local_addr;
  uint32_t sent = 0u;
  while (sent < BOZ_HOST_SEARCH_BATCH) {
    const uint32_t distance = host_search.step / 2u + 1u;
    if (distance > BOZ_HOST_SEARCH_MAX_DISTANCE) {
      host_search.active = 0;
      return;
    }
    const uint32_t target = (host_search.step & 1u) ? local - distance : local + distance;
    host_search.step++;
    if (((target ^ local) & mask) != 0u || (target & ~mask) == 0u || (target & ~mask) == ~mask) {
      continue;
    }

    SceNetSockaddrIn to;
    memset(&to, 0, sizeof(to));
    to.sin_len = sizeof(to);
    to.sin_family = SCE_NET_AF_INET;
    to.sin_addr.s_addr = __builtin_bswap32(target);
    to.sin_port = host_search.port_be;
    int result = sceNetSendto(fd, host_search.probe, sizeof(host_search.probe), SCE_NET_MSG_DONTWAIT, (const SceNetSockaddr *)&to, sizeof(to));
    (void)result;
    boz_multiplayer_trace("host search %08x result=%d", (unsigned)target, result);
    sent++;
  }
}

/* Replaces the STUN socket manager's lookup of a socket by peer endpoint. When
 * our own pending join has an unusable private address, the first packet from
 * the published port supplies the real one. */
static BozStunSocketEntry *stun_socket_find_hook(BozStunSocketManager *manager, const uint8_t *endpoint) {
  const uint32_t type = *(const uint32_t *)(endpoint + BOZ_ENDPOINT_TYPE_OFFSET);
  const uint32_t addr = *(const uint32_t *)endpoint;
  const uint16_t port = *(const uint16_t *)(endpoint + BOZ_ENDPOINT_PORT_OFFSET);

  for (uint32_t i = 0; i < manager->count; i++) {
    const uint8_t *peer = manager->entries[i].socket + BOZ_STUN_SOCKET_ENDPOINT_OFFSET;
    if (type == BOZ_ENDPOINT_IPV4) {
      if (*(const uint32_t *)peer == addr && *(const uint16_t *)(peer + BOZ_ENDPOINT_PORT_OFFSET) == port) {
        return &manager->entries[i];
      }
    } else if (network_endpoint_equals(endpoint, peer)) {
      return &manager->entries[i];
    }
  }

  boz_multiplayer_trace("peer lookup miss type=%u %08x:%u sockets=%u", (unsigned)type, (unsigned)addr, port, (unsigned)manager->count);
  for (uint32_t i = 0; i < manager->count; i++) {
    const uint8_t *socket = manager->entries[i].socket;
    boz_multiplayer_trace("  socket %u state=%u outgoing=%u timeout=%d %08x:%u other=%08x:%u private=%u type=%u", (unsigned)i,
                          (unsigned)manager->entries[i].state, socket[BOZ_STUN_SOCKET_OUTGOING_OFFSET], (int)manager->entries[i].timeout,
                          (unsigned)*(const uint32_t *)(socket + 0x118), *(const uint16_t *)(socket + 0x11C), (unsigned)*(const uint32_t *)(socket + 0x120),
                          *(const uint16_t *)(socket + 0x124), socket[0x128], (unsigned)*(const uint32_t *)(socket + 0x21C));
  }

  if (type != BOZ_ENDPOINT_IPV4 || !*demonware_connection_global || is_unusable_private_addr(addr)) {
    return NULL;
  }

  for (uint32_t i = 0; i < manager->count; i++) {
    BozStunSocketEntry *entry = &manager->entries[i];
    uint8_t *peer = entry->socket + BOZ_STUN_SOCKET_ENDPOINT_OFFSET;
    if (entry->state == BOZ_STUN_SOCKET_STATE_CONNECTING && entry->socket[BOZ_STUN_SOCKET_OUTGOING_OFFSET] &&
        *(const uint32_t *)(peer + BOZ_ENDPOINT_TYPE_OFFSET) == BOZ_ENDPOINT_STUN && peer[BOZ_ENDPOINT_USES_PRIVATE_OFFSET] == 1u &&
        is_unusable_private_addr(*(const uint32_t *)peer) && *(const uint16_t *)(peer + BOZ_ENDPOINT_PORT_OFFSET) == port) {
      *(uint32_t *)peer = addr;
      host_search.active = 0;
      boz_multiplayer_trace("  adopted %08x:%u", (unsigned)addr, port);
      return entry;
    }
  }
  return NULL;
}

static int is_ios_voice_addr(const uint8_t *record) {
  static const uint8_t zero[16];
  return record[0] == 0u ? memcmp(record + 8, zero, 16) == 0 : record[0] == 1u && memcmp(record + 4, zero, 4) == 0;
}

/* Replaces CEventVoiceChatCTRL::serialize. Read as Android's 12 bytes, the iOS
 * addresses turn into an unrelated IPv4 address, which the voice session then
 * greets on every frame. Voice chat with iOS is not supported, so consume the
 * whole message and clear its ID, which makes every listener ignore it. */
static void voice_event_serialize_hook(uint8_t *event, BozNetworkBuffer *buffer) {
  routable_event_serialize(event, buffer);
  if (!buffer->is_writing && buffer->readable >= BOZ_IOS_VOICE_ADDRS_SIZE && is_ios_voice_addr(buffer->read_cursor) &&
      is_ios_voice_addr(buffer->read_cursor + BOZ_IOS_VOICE_ADDR_SIZE)) {
    uint8_t ios_addrs[BOZ_IOS_VOICE_ADDRS_SIZE];
    network_buffer_read(buffer, ios_addrs, sizeof(ios_addrs));
    *(uint32_t *)(event + BOZ_EVENT_ID_OFFSET) = 0u;
    boz_multiplayer_trace("ignored iOS voice addresses");
    return;
  }

  network_buffer_serialize_u32(buffer, event + BOZ_VOICE_EVENT_PUBLIC_IP_OFFSET);
  network_buffer_serialize_u16(buffer, event + BOZ_VOICE_EVENT_PUBLIC_PORT_OFFSET);
  network_buffer_serialize_u32(buffer, event + BOZ_VOICE_EVENT_PRIVATE_IP_OFFSET);
  network_buffer_serialize_u16(buffer, event + BOZ_VOICE_EVENT_PRIVATE_PORT_OFFSET);
}

/* 64-bit iOS writes a replicated vector's length as an eight-byte size_t,
 * although every release, iOS included, reads four bytes. Drop the extra word
 * only when the exact message size proves that it is there. */
__attribute__((used, noinline)) static void drop_ios_vector_count_padding(const BozReflectPropertySpec *spec, BozNetworkBuffer *buffer, uint32_t element_size) {
  if (buffer->is_writing || spec->count != 1u || buffer->readable < 8u) {
    return;
  }

  /* Serialized size of the properties that follow, in name-hash order. */
  uint32_t trailing_size;
  if (strcmp(spec->name, "entsList") == 0 || strcmp(spec->name, "m_ActiveShieldSegments") == 0) {
    trailing_size = 0u;
  } else if (strcmp(spec->name, "playerNamedHashes") == 0) {
    trailing_size = 5u; /* stateAfterWormhole, allowProjectorRoomTeleport */
  } else {
    return;
  }

  uint32_t count;
  uint32_t high_word;
  memcpy(&count, buffer->read_cursor, sizeof(count));
  memcpy(&high_word, buffer->read_cursor + 4, sizeof(high_word));
  if (high_word != 0u || count > 0x400u || buffer->readable != 8u + count * element_size + trailing_size) {
    return;
  }

  memcpy(buffer->read_cursor + 4, &count, sizeof(count));
  buffer->read_cursor += 4;
  buffer->readable -= 4u;
  buffer->writable += 4u;
}

__attribute__((naked)) static void vector_uint_read_hook(void) {
  __asm__ volatile("push {r0, r1, r2, lr}\n"
                   "mov r1, r2\n"
                   "movs r2, #4\n"
                   "bl drop_ios_vector_count_padding\n"
                   "pop {r0, r1, r2, lr}\n"
                   "push.w {r0, r1, r2, r4, r5, r6, r7, r8, r9, lr}\n"
                   "mov r9, r0\n"
                   "mov r7, r2\n"
                   "movw r12, #:lower16:vector_uint_read_continue\n"
                   "movt r12, #:upper16:vector_uint_read_continue\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

__attribute__((naked)) static void vector_bool_read_hook(void) {
  __asm__ volatile("push {r0, r1, r2, lr}\n"
                   "mov r1, r2\n"
                   "movs r2, #1\n"
                   "bl drop_ios_vector_count_padding\n"
                   "pop {r0, r1, r2, lr}\n"
                   "push.w {r0, r1, r2, r4, r5, r6, r7, r8, r9, lr}\n"
                   "mov r8, r0\n"
                   "mov r9, r1\n"
                   "movw r12, #:lower16:vector_bool_read_continue\n"
                   "movt r12, #:upper16:vector_bool_read_continue\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

typedef struct BozCrossplayPatch {
  uint32_t address;
  uint32_t expected[2];
  uintptr_t hook;
} BozCrossplayPatch;

static int write_thumb_trampoline(uintptr_t target, uintptr_t hook) {
  uint32_t patch[2] = {
      0xf000f8dfu, // LDR.W PC, [PC, #0]
      (uint32_t)hook | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return 0;
}

void boz_multiplayer_crossplay_install_runtime(void) {
  if (crossplay_patches_installed) {
    return;
  }

  /* Hosts must be able to read what they send back, so the readers go first. */
  const BozCrossplayPatch patches[] = {
      {BOZ_MATCHMAKING_DESERIALIZE_TAIL_ADDR, {0xb0094620u, 0xbf00bdf0u}, (uintptr_t)matchmaking_deserialize_tail_hook},
      {BOZ_STUN_SOCKET_FIND_ADDR, {0x4607b5f8u, 0x460d6884u}, (uintptr_t)stun_socket_find_hook},
      {BOZ_NETWORK_ENDPOINT_SERIALIZE_ADDR, {0x3020f890u, 0xf7fdb10bu}, (uintptr_t)network_endpoint_serialize_hook},
      {BOZ_VOICE_EVENT_SERIALIZE_ADDR, {0x460db538u, 0xf03d4604u}, (uintptr_t)voice_event_serialize_hook},
      {BOZ_REFLECT_VECTOR_UINT_READ_ADDR, {0x43f7e92du, 0x46174681u}, (uintptr_t)vector_uint_read_hook},
      {BOZ_REFLECT_VECTOR_BOOL_READ_ADDR, {0x43f7e92du, 0x46894680u}, (uintptr_t)vector_bool_read_hook},
      {BOZ_MATCHMAKING_SET_HOST_ADDR_ADDR, {0x4605b538u, 0xf100680cu}, (uintptr_t)set_host_addr_hook},
      {BOZ_ROOMS_FOUND_ADDR, {0x4ff7e92du, 0x6ab6f500u}, (uintptr_t)rooms_found_hook},
  };
  const uint32_t patch_count = sizeof(patches) / sizeof(patches[0]);

  uintptr_t serialize = s3e_vita_runtime_addr(BOZ_COMMON_ADDR_SERIALIZE_ADDR);
  uintptr_t endpoint_write = s3e_vita_runtime_addr(BOZ_NETWORK_ENDPOINT_WRITE_ADDR);
  uintptr_t endpoint_read = s3e_vita_runtime_addr(BOZ_NETWORK_ENDPOINT_READ_ADDR);
  uintptr_t endpoint_equals = s3e_vita_runtime_addr(BOZ_NETWORK_ENDPOINT_EQUALS_ADDR);
  uintptr_t routable_serialize = s3e_vita_runtime_addr(BOZ_ROUTABLE_EVENT_SERIALIZE_ADDR);
  uintptr_t serialize_u32 = s3e_vita_runtime_addr(BOZ_NETWORK_BUFFER_SERIALIZE_U32_ADDR);
  uintptr_t serialize_u16 = s3e_vita_runtime_addr(BOZ_NETWORK_BUFFER_SERIALIZE_U16_ADDR);
  uintptr_t buffer_read = s3e_vita_runtime_addr(BOZ_NETWORK_BUFFER_READ_ADDR);
  uintptr_t demonware_connection = s3e_vita_runtime_addr(BOZ_DEMONWARE_CONNECTION_GLOBAL_ADDR);
  uintptr_t uint_continue = s3e_vita_runtime_addr(BOZ_REFLECT_VECTOR_UINT_READ_CONTINUE_ADDR);
  uintptr_t bool_continue = s3e_vita_runtime_addr(BOZ_REFLECT_VECTOR_BOOL_READ_CONTINUE_ADDR);
  uintptr_t rooms_continue = s3e_vita_runtime_addr(BOZ_ROOMS_FOUND_CONTINUE_ADDR);
  if (!serialize || !endpoint_write || !endpoint_read || !endpoint_equals || !routable_serialize || !serialize_u32 || !serialize_u16 || !buffer_read || !demonware_connection || !uint_continue || !bool_continue || !rooms_continue) {
    return;
  }

  /* All or nothing: validate every site before changing the first one. */
  for (uint32_t i = 0; i < patch_count; i++) {
    uintptr_t target = s3e_vita_runtime_addr(patches[i].address);
    if (!target || memcmp((const void *)target, patches[i].expected, sizeof(patches[i].expected)) != 0) {
      return;
    }
  }

  common_addr_serialize = (BozCommonAddrSerializeFn)(serialize | 1u);
  network_endpoint_write = (BozNetworkEndpointFn)(endpoint_write | 1u);
  network_endpoint_read = (BozNetworkEndpointFn)(endpoint_read | 1u);
  network_endpoint_equals = (BozNetworkEndpointEqualsFn)(endpoint_equals | 1u);
  routable_event_serialize = (BozEventSerializeFn)(routable_serialize | 1u);
  network_buffer_serialize_u32 = (BozNetworkBufferSerializeFn)(serialize_u32 | 1u);
  network_buffer_serialize_u16 = (BozNetworkBufferSerializeFn)(serialize_u16 | 1u);
  network_buffer_read = (BozNetworkBufferReadFn)(buffer_read | 1u);
  demonware_connection_global = (void *const *)demonware_connection;
  vector_uint_read_continue = uint_continue | 1u;
  vector_bool_read_continue = bool_continue | 1u;
  rooms_found_continue = rooms_continue | 1u;
  crossplay_patches_installed = 1;
  boz_multiplayer_trace("crossplay patches installed");

  for (uint32_t i = 0; i < patch_count; i++) {
    if (write_thumb_trampoline(s3e_vita_runtime_addr(patches[i].address), patches[i].hook) < 0) {
      return;
    }
  }
}
