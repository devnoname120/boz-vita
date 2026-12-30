import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class MultiplayerCrossplaySourceTests(unittest.TestCase):
    def setUp(self):
        self.source = read_source("source/boz/boz_multiplayer_crossplay.c")

    def test_module_is_built_configured_and_installed(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertIn(
            "source/boz/boz_multiplayer_crossplay.c", read_source("CMakeLists.txt")
        )
        self.assertIn(
            "boz_multiplayer_crossplay_install_runtime();",
            read_source("source/boz/boz_game_patches.c"),
        )
        self.assertIn("boz_multiplayer_crossplay_reset_config();", host_source)
        self.assertIn(
            "boz_multiplayer_crossplay_parse_config_entry(key, value_text)", host_source
        )

    def test_version_is_reported_to_the_server(self):
        patches = read_source("source/boz/boz_game_patches.c")
        server = read_source("tools/boz_multiplayer_server/client.go")

        self.assertIn("#define BOZ_LOGIN_REPORT_TYPE_ADDR 0x4A1B5CC8u", patches)
        self.assertIn("#define BOZ_ONLINE_PLATFORM_VITA 1u", patches)
        self.assertIn("  boz_online_version_install_runtime();", patches)
        self.assertIn("clientPlatformShift = 6", server)
        self.assertLess(
            server.index("clientPlatformUnknown clientPlatform = iota"),
            server.index("\tclientPlatformVita\n\tclientPlatformIOS\n\tclientPlatformAndroid"),
        )

    def test_rooms_with_other_maps_are_skipped(self):
        maps = self.source.split("static int is_installed_map", 1)[1].split("default:", 1)[0]
        names = ("kino", "ascension", "callofthedead", "deadops", "vote_room", "")
        names += tuple("s_" + name for name in names)
        self.assertEqual(maps.count("case "), len(names))
        for name in names:
            value = 5381
            for character in name.encode():
                value = (value * 33 + character) & 0xFFFFFFFF
            self.assertIn(f"case 0x{value:08X}u: /* {name or 'empty'}", maps)

    def test_same_wifi_format_defaults_to_ios(self):
        self.assertEqual(self.source.count("ios_private_addr_enabled = 1;"), 2)
        self.assertIn('strcasecmp(key, "multiplayer_same_wifi_guests")', self.source)
        self.assertIn('strcasecmp(value_text, "legacy") != 0', self.source)
        self.assertIn("| `multiplayer_same_wifi_guests` |", read_source("README.md"))

    def test_host_blob_layouts_match_both_games(self):
        for definition in (
            "BOZ_ANDROID_COMMON_ADDR_SIZE 0x25u",
            "BOZ_ANDROID_PUBLIC_ADDR_OFFSET 0x1Eu",
            "BOZ_ANDROID_NAT_TYPE_OFFSET 0x24u",
            "BOZ_IOS_COMMON_ADDR_SIZE 0x73u",
            "BOZ_IOS_PUBLIC_ADDR_OFFSET 0x5Fu",
            "BOZ_IOS_NAT_TYPE_OFFSET 0x72u",
            "BOZ_IOS_ADDR_PORT_OFFSET 0x11u",
        ):
            self.assertIn("#define " + definition, self.source)

        # Android and iOS store five local addresses, a public one and a NAT byte.
        self.assertEqual(6 * (4 + 2) + 1, 0x25)
        self.assertEqual(6 * (1 + 16 + 2) + 1, 0x73)
        self.assertEqual(5 * (4 + 2), 0x1E)
        self.assertEqual(5 * (1 + 16 + 2), 0x5F)

    def test_vita_marker_avoids_every_byte_the_games_read(self):
        read_by_a_game = set(range(0x00, 0x13)) | set(range(0x1E, 0x25)) | set(range(0x5F, 0x73))
        marker = set(range(0x40, 0x4A))

        self.assertIn("BOZ_CROSSPLAY_MARKER_OFFSET 0x40u", self.source)
        self.assertIn("BOZ_CROSSPLAY_PRIVATE_ADDR_OFFSET 0x44u", self.source)
        self.assertFalse(read_by_a_game & marker)

    def test_every_site_is_validated_before_the_first_write(self):
        install = self.source[
            self.source.index("void boz_multiplayer_crossplay_install_runtime(void)") :
        ]

        self.assertLess(install.index("memcmp("), install.index("write_thumb_trampoline("))
        for address, first, second in (
            ("BOZ_MATCHMAKING_DESERIALIZE_TAIL_ADDR", "0xb0094620u", "0xbf00bdf0u"),
            ("BOZ_STUN_SOCKET_FIND_ADDR", "0x4607b5f8u", "0x460d6884u"),
            ("BOZ_NETWORK_ENDPOINT_SERIALIZE_ADDR", "0x3020f890u", "0xf7fdb10bu"),
            ("BOZ_REFLECT_VECTOR_UINT_READ_ADDR", "0x43f7e92du", "0x46174681u"),
            ("BOZ_REFLECT_VECTOR_BOOL_READ_ADDR", "0x43f7e92du", "0x46894680u"),
            ("BOZ_MATCHMAKING_SET_HOST_ADDR_ADDR", "0x4605b538u", "0xf100680cu"),
        ):
            self.assertIn(f"{{{address}, {{{first}, {second}}}", install)

    def test_trampoline_targets_are_word_aligned(self):
        for address in (0x4A010A64, 0x4A010A10, 0x4A0D02B0, 0x4A0CDEDC, 0x4A0B29A4, 0x4A0B2C28):
            self.assertEqual(address % 4, 0)
            self.assertIn(f"0x{address:08X}u", self.source)

    def test_local_play_endpoint_encoding_is_unchanged(self):
        self.assertEqual(self.source.count("if (*demonware_connection_global &&"), 2)

    def test_ios_host_address_is_learned_only_for_our_own_pending_join(self):
        hook = self.source[
            self.source.index("static BozStunSocketEntry *stun_socket_find_hook(") :
        ]
        hook = hook[: hook.index("\n}\n")]

        for condition in (
            "!*demonware_connection_global",
            "entry->state == BOZ_STUN_SOCKET_STATE_CONNECTING",
            "entry->socket[BOZ_STUN_SOCKET_OUTGOING_OFFSET]",
            "peer[BOZ_ENDPOINT_USES_PRIVATE_OFFSET] == 1u",
            "is_unusable_private_addr(*(const uint32_t *)peer)",
            "*(const uint16_t *)(peer + BOZ_ENDPOINT_PORT_OFFSET) == port",
        ):
            self.assertIn(condition, hook)

    def test_host_search_replaces_only_probes_to_an_unusable_address(self):
        redirect = self.source[
            self.source.index("int boz_multiplayer_crossplay_redirect_probe(") :
        ]
        redirect = redirect[: redirect.index("\n}\n")]
        for condition in (
            "!crossplay_patches_installed",
            "!*demonware_connection_global",
            "size != BOZ_STUN_PROBE_SIZE",
            "!is_unusable_private_addr(__builtin_bswap32(addr_be))",
            "magic != BOZ_STUN_PROBE_MAGIC",
        ):
            self.assertIn(condition, redirect)

        compat = read_source("source/marmalade/s3e_compat.c")
        self.assertIn("boz_multiplayer_crossplay_redirect_probe(s->fd, buf,", compat)
        self.assertIn("boz_multiplayer_crossplay_poll_host_search(s->fd);", compat)

    def test_host_search_stays_in_the_local_network(self):
        self.assertIn("host_search.netmask | 0xFFFFFF00u", self.source)
        self.assertIn("((target ^ local) & mask) != 0u", self.source)

    def test_ios_voice_addresses_are_consumed_and_ignored(self):
        hook = self.source[
            self.source.index("static void voice_event_serialize_hook(") :
        ]
        hook = hook[: hook.index("\n}\n")]
        self.assertIn("!buffer->is_writing", hook)
        self.assertIn("buffer->readable >= BOZ_IOS_VOICE_ADDRS_SIZE", hook)
        self.assertEqual(hook.count("is_ios_voice_addr("), 2)
        self.assertIn("*(uint32_t *)(event + BOZ_EVENT_ID_OFFSET) = 0u;", hook)

    def test_vector_padding_is_dropped_only_on_an_exact_size_match(self):
        self.assertIn(
            "buffer->readable != 8u + count * element_size + trailing_size", self.source
        )
        self.assertIn("high_word != 0u", self.source)


if __name__ == "__main__":
    unittest.main()
