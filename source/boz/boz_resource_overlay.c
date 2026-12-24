#include "boz/boz_resource_overlay.h"

#include "boz/boz_cotd_cast.h"
#include "boz/boz_s3e_host.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#define BOZ_TOUCH_JOYSTICK_GROUP_NAME "ingame.group.bin"
#define BOZ_TOUCH_JOYSTICK_ATLAS_WIDTH 1024u
#define BOZ_TOUCH_JOYSTICK_ATLAS_HEIGHT 512u
#define BOZ_TOUCH_JOYSTICK_ATLAS_PITCH 2048u
#define BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE 28u
#define BOZ_TOUCH_JOYSTICK_LAYOUT_STATE_COUNT 4u

#define BOZ_MENU_SWF_NAME "fe_v4_cs4_swf.bin"
#define BOZ_MENU_SWF_SIZE 589411u
#define BOZ_MENU_SWF_COTD_SWITCH_DEFAULT_JUMP_OFFSET 0x00089ca2u
#define BOZ_MENU_SWF_COTD_SWITCH_DEADOPS_JUMP_OFFSET 0x00089d0bu
#define BOZ_MENU_SWF_COTD_CAST_COMPUTE_OFFSET 0x00089d0du
#define BOZ_MENU_SWF_COTD_SELECTOR_MAIN_OFFSET 0x00089e4au
#define BOZ_MENU_SWF_COTD_SELECTOR_TAIL_OFFSET 0x00089f56u
#define BOZ_MENU_SWF_PLAY_ONLINE_COLOR_OFFSET 0x0006730cu
#define BOZ_MENU_SWF_PLAY_ONLINE_HTML_COLOR_OFFSET 0x00067355u
#define BOZ_MENU_SWF_COTD_SARAH_MATRIX_OFFSET 0x0006e502u
#define BOZ_MENU_SWF_COTD_ROBERT_MATRIX_OFFSET 0x0006e51du
#define BOZ_MENU_SWF_COTD_MICHAEL_MATRIX_OFFSET 0x0006e539u
#define BOZ_MENU_SWF_COTD_DANNY_MATRIX_OFFSET 0x0006e556u

/* Both stock switch exits must skip the expanded normal-map/COTD block and
 * land on the replacement arrow-visibility code. */
static const uint8_t boz_menu_swf_cotd_switch_default_jump_original[] = {
    0xb7, 0x02,
};
static const uint8_t boz_menu_swf_cotd_switch_default_jump_patch[] = {
    0x27, 0x03,
};
static const uint8_t boz_menu_swf_cotd_switch_deadops_jump_original[] = {
    0x4e, 0x02,
};
static const uint8_t boz_menu_swf_cotd_switch_deadops_jump_patch[] = {
    0xbe, 0x02,
};

static const uint8_t boz_menu_swf_cotd_cast_compute_original[] = {
    0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x25, 0x4e,
    0x96, 0x09, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x49, 0x87, 0x01, 0x00,
    0x07, 0x17, 0x96, 0x02, 0x00, 0x04, 0x07, 0x4c,
};

/* Index four is COTD; retain the stock index-zero tutorial test on the stack. */
static const uint8_t boz_menu_swf_cotd_cast_compute_patch[] = {
    0x96, 0x07, 0x00, 0x04, 0x04, 0x07, 0x04, 0x00,
    0x00, 0x00, 0x49, 0x87, 0x01, 0x00, 0x07, 0x12,
    0x87, 0x01, 0x00, 0x06, 0x17, 0x96, 0x02, 0x00,
    0x04, 0x04, 0x12, 0x87, 0x01, 0x00, 0x05, 0x4c,
};

/*
 * The SWF already contains four actor TextFields, all authored with fontId=21
 * and a white text color.  GameSWF cannot safely select that font by its
 * internal name because three embedded fonts are all named CCAdamKubert; its
 * HTML lookup resolves to the thin fontId=575.  Assign plain text after the
 * selector changes the character-panel timeline so each field retains its
 * authored font.  The measured translations below keep every label within its
 * selector cell and clear of the portraits.  The stack-balanced AVM1 bytecode
 * exactly replaces the stock selector span.
 */
static const uint8_t boz_menu_swf_cotd_selector_main_original[] = {
    0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08,
    0x33, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x42, 0x4e, 0x96, 0x04, 0x00, 0x08,
    0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e,
    0x96, 0x02, 0x00, 0x08, 0x33, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x43, 0x4e,
    0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04,
    0x01, 0x08, 0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x33, 0x4e, 0x96, 0x02,
    0x00, 0x08, 0x44, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x01, 0x4f,
    0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08,
    0x33, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x45, 0x4e, 0x96, 0x04, 0x00, 0x08,
    0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e,
    0x96, 0x02, 0x00, 0x08, 0x33, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x46, 0x4e,
    0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04,
    0x01, 0x08, 0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x33, 0x4e, 0x96, 0x02,
    0x00, 0x08, 0x47, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f,
    0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08,
    0x33, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x48, 0x4e, 0x96, 0x04, 0x00, 0x08,
    0x30, 0x05, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e,
    0x96, 0x02, 0x00, 0x08, 0x33, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x49, 0x4e,
    0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04,
    0x01, 0x08, 0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x2f, 0x4e, 0x96, 0x04,
    0x00, 0x08, 0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08,
    0x1b, 0x4e, 0x96, 0x02, 0x00, 0x08, 0x31, 0x4e, 0x96, 0x04, 0x00, 0x08,
    0x30, 0x05, 0x01, 0x4f,
};

static const uint8_t boz_menu_swf_cotd_selector_main_patch[] = {
    0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1b, 0x4e, 0x87, 0x01, 0x00, 0x02,
    0x96, 0x02, 0x00, 0x08, 0x33, 0x4e, 0x87, 0x01, 0x00, 0x03, 0x17, 0x96,
    0x04, 0x00, 0x04, 0x03, 0x08, 0x42, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30,
    0x04, 0x06, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x43, 0x4e, 0x96,
    0x04, 0x00, 0x08, 0x30, 0x04, 0x06, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03,
    0x08, 0x44, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x04, 0x06, 0x4f, 0x96,
    0x04, 0x00, 0x04, 0x03, 0x08, 0x45, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30,
    0x04, 0x06, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x46, 0x4e, 0x96,
    0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03,
    0x08, 0x47, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x96,
    0x04, 0x00, 0x04, 0x03, 0x08, 0x48, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30,
    0x05, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x49, 0x4e, 0x96,
    0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x96, 0x06, 0x00, 0x00, 0x74,
    0x65, 0x78, 0x74, 0x00, 0x87, 0x01, 0x00, 0x05, 0x17, 0x96, 0x04, 0x00,
    0x04, 0x03, 0x08, 0x46, 0x4e, 0x96, 0x0f, 0x00, 0x04, 0x05, 0x00, 0x44,
    0x41, 0x4e, 0x4e, 0x59, 0x0a, 0x54, 0x52, 0x45, 0x4a, 0x4f, 0x00, 0x4f,
    0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x47, 0x4e, 0x96, 0x12, 0x00, 0x04,
    0x05, 0x00, 0x4d, 0x49, 0x43, 0x48, 0x41, 0x45, 0x4c, 0x0a, 0x52, 0x4f,
    0x4f, 0x4b, 0x45, 0x52, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03, 0x08,
    0x48, 0x4e, 0x96, 0x12, 0x00, 0x04, 0x05, 0x00, 0x52, 0x4f, 0x42, 0x45,
    0x52, 0x54, 0x0a, 0x45, 0x4e, 0x47, 0x4c, 0x55, 0x4e, 0x44, 0x00, 0x4f,
    0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x49, 0x4e, 0x96, 0x19, 0x00, 0x04,
    0x05, 0x00, 0x53, 0x41,
};

static const uint8_t boz_menu_swf_cotd_selector_tail_original[] = {
    0x99, 0x02, 0x00, 0x00, 0x00, 0x96, 0x0b, 0x00, 0x04, 0x04, 0x06, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x49, 0x12, 0x9d, 0x02, 0x00,
    0x25, 0x00, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1f, 0x4e, 0x96, 0x04,
    0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08,
    0x23, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x01, 0x4f, 0x99, 0x02,
    0x00, 0x65, 0x00, 0x96, 0x06, 0x00, 0x04, 0x04, 0x04, 0x01, 0x08, 0x11,
    0x4e, 0x96, 0x02, 0x00, 0x08, 0x12, 0x4e, 0x96, 0x05, 0x00, 0x07, 0x01,
    0x00, 0x00, 0x00, 0x0b, 0x49, 0x12, 0x9d, 0x02, 0x00, 0x25, 0x00, 0x96,
    0x04, 0x00, 0x04, 0x01, 0x08, 0x1f, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30,
    0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x23, 0x4e, 0x96,
    0x04, 0x00, 0x08, 0x30, 0x05, 0x00, 0x4f, 0x99, 0x02, 0x00, 0x20, 0x00,
    0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1f, 0x4e, 0x96, 0x04, 0x00, 0x08,
    0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x23, 0x4e,
    0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x01, 0x4f,
};

static const uint8_t boz_menu_swf_cotd_selector_tail_patch[] = {
    0x52, 0x41, 0x48, 0x0a, 0x4d, 0x49, 0x43, 0x48, 0x45, 0x4c, 0x4c, 0x45,
    0x0a, 0x47, 0x45, 0x4c, 0x4c, 0x41, 0x52, 0x00, 0x4f, 0x96, 0x04, 0x00,
    0x04, 0x03, 0x08, 0x46, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x04, 0x07,
    0x4f, 0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x47, 0x4e, 0x96, 0x04, 0x00,
    0x08, 0x30, 0x04, 0x07, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x03, 0x08, 0x48,
    0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x04, 0x07, 0x4f, 0x96, 0x04, 0x00,
    0x04, 0x03, 0x08, 0x49, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x04, 0x07,
    0x4f, 0x96, 0x04, 0x00, 0x04, 0x02, 0x08, 0x2f, 0x4e, 0x96, 0x04, 0x00,
    0x08, 0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x02, 0x08, 0x31,
    0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x05, 0x01, 0x4f, 0x96, 0x04, 0x00,
    0x04, 0x01, 0x08, 0x1f, 0x4e, 0x96, 0x04, 0x00, 0x08, 0x30, 0x04, 0x04,
    0x12, 0x12, 0x4f, 0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x23, 0x4e, 0x96,
    0x09, 0x00, 0x08, 0x30, 0x04, 0x04, 0x07, 0x04, 0x00, 0x00, 0x00, 0x49,
    0x12, 0x4f, 0x96, 0x02, 0x00, 0x05, 0x00, 0x17,
};

static const uint8_t boz_menu_swf_cotd_actor_matrix_original[][10] = {
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3e, 0xd5, 0x88, 0xc8, 0x40},
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3e, 0x90, 0x48, 0x0a, 0x90},
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3e, 0x93, 0x0f, 0xa2, 0xf0},
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3e, 0xd6, 0xf7, 0x01, 0x10},
};

static const uint8_t boz_menu_swf_cotd_actor_matrix_patch[][10] = {
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3f, 0xf1, 0x48, 0xbe, 0xa0},
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3f, 0xb0, 0x68, 0x00, 0xf0},
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3f, 0xb0, 0x0f, 0x99, 0x50},
    {0xc5, 0x97, 0x94, 0xcb, 0xca, 0x3f, 0xf0, 0x36, 0xf7, 0x70},
};

typedef struct {
  uint32 offset;
  const uint8_t *original;
  const uint8_t *replacement;
  uint32 size;
} BozMenuSwfPatchSpan;

static const BozMenuSwfPatchSpan boz_menu_swf_cotd_cast_patches[] = {
    {BOZ_MENU_SWF_COTD_SARAH_MATRIX_OFFSET, boz_menu_swf_cotd_actor_matrix_original[0],
     boz_menu_swf_cotd_actor_matrix_patch[0], sizeof(boz_menu_swf_cotd_actor_matrix_patch[0])},
    {BOZ_MENU_SWF_COTD_ROBERT_MATRIX_OFFSET, boz_menu_swf_cotd_actor_matrix_original[1],
     boz_menu_swf_cotd_actor_matrix_patch[1], sizeof(boz_menu_swf_cotd_actor_matrix_patch[1])},
    {BOZ_MENU_SWF_COTD_MICHAEL_MATRIX_OFFSET, boz_menu_swf_cotd_actor_matrix_original[2],
     boz_menu_swf_cotd_actor_matrix_patch[2], sizeof(boz_menu_swf_cotd_actor_matrix_patch[2])},
    {BOZ_MENU_SWF_COTD_DANNY_MATRIX_OFFSET, boz_menu_swf_cotd_actor_matrix_original[3],
     boz_menu_swf_cotd_actor_matrix_patch[3], sizeof(boz_menu_swf_cotd_actor_matrix_patch[3])},
    {BOZ_MENU_SWF_COTD_SWITCH_DEFAULT_JUMP_OFFSET, boz_menu_swf_cotd_switch_default_jump_original,
     boz_menu_swf_cotd_switch_default_jump_patch, sizeof(boz_menu_swf_cotd_switch_default_jump_patch)},
    {BOZ_MENU_SWF_COTD_SWITCH_DEADOPS_JUMP_OFFSET, boz_menu_swf_cotd_switch_deadops_jump_original,
     boz_menu_swf_cotd_switch_deadops_jump_patch, sizeof(boz_menu_swf_cotd_switch_deadops_jump_patch)},
    {BOZ_MENU_SWF_COTD_CAST_COMPUTE_OFFSET, boz_menu_swf_cotd_cast_compute_original,
     boz_menu_swf_cotd_cast_compute_patch, sizeof(boz_menu_swf_cotd_cast_compute_original)},
    {BOZ_MENU_SWF_COTD_SELECTOR_MAIN_OFFSET, boz_menu_swf_cotd_selector_main_original,
     boz_menu_swf_cotd_selector_main_patch, sizeof(boz_menu_swf_cotd_selector_main_original)},
    {BOZ_MENU_SWF_COTD_SELECTOR_TAIL_OFFSET, boz_menu_swf_cotd_selector_tail_original,
     boz_menu_swf_cotd_selector_tail_patch, sizeof(boz_menu_swf_cotd_selector_tail_original)},
};

/* The Android menu authored the "play ONLINE" label in #cccccc, which makes a
 * working button look disabled. The iOS menu and its neighbours use white. */
static const uint8_t boz_menu_swf_play_online_color_original[] = {0xcc, 0xcc, 0xcc, 0xff};
static const uint8_t boz_menu_swf_play_online_color_patch[] = {0xff, 0xff, 0xff, 0xff};
static const uint8_t boz_menu_swf_play_online_html_color_original[] = {'#', 'c', 'c', 'c', 'c', 'c', 'c'};
static const uint8_t boz_menu_swf_play_online_html_color_patch[] = {'#', 'f', 'f', 'f', 'f', 'f', 'f'};

static const BozMenuSwfPatchSpan boz_menu_swf_play_online_patches[] = {
    {BOZ_MENU_SWF_PLAY_ONLINE_COLOR_OFFSET, boz_menu_swf_play_online_color_original,
     boz_menu_swf_play_online_color_patch, sizeof(boz_menu_swf_play_online_color_patch)},
    {BOZ_MENU_SWF_PLAY_ONLINE_HTML_COLOR_OFFSET, boz_menu_swf_play_online_html_color_original,
     boz_menu_swf_play_online_html_color_patch, sizeof(boz_menu_swf_play_online_html_color_patch)},
};

_Static_assert(sizeof(boz_menu_swf_cotd_cast_compute_original) == sizeof(boz_menu_swf_cotd_cast_compute_patch),
               "COTD cast SWF compute patch must preserve layout");
_Static_assert(sizeof(boz_menu_swf_cotd_switch_default_jump_original) ==
                   sizeof(boz_menu_swf_cotd_switch_default_jump_patch),
               "COTD default switch jump patch must preserve layout");
_Static_assert(sizeof(boz_menu_swf_cotd_switch_deadops_jump_original) ==
                   sizeof(boz_menu_swf_cotd_switch_deadops_jump_patch),
               "COTD Dead Ops switch jump patch must preserve layout");
_Static_assert(sizeof(boz_menu_swf_cotd_selector_main_original) == sizeof(boz_menu_swf_cotd_selector_main_patch),
               "COTD selector main SWF patch must preserve layout");
_Static_assert(sizeof(boz_menu_swf_cotd_selector_tail_original) == sizeof(boz_menu_swf_cotd_selector_tail_patch),
               "COTD selector tail SWF patch must preserve layout");
_Static_assert(sizeof(boz_menu_swf_cotd_actor_matrix_original) == sizeof(boz_menu_swf_cotd_actor_matrix_patch),
               "COTD actor matrix SWF patches must preserve layout");

typedef struct {
  uint64 file_size;
  uint64 atlas_offset;
} BozTouchJoystickAtlasLayout;

typedef struct {
  uint32 x;
  uint32 y;
  uint32 width;
  uint32 height;
} BozFilePatchRect;

typedef struct {
  uint32 file_id;
  uint32 header_seen_mask;
  uint64 atlas_offset;
  uint8 header[BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE];
  int header_checked;
  int header_valid;
} BozTouchJoystickLayoutState;

static const BozTouchJoystickAtlasLayout boz_touch_joystick_atlas_layouts[] = {
    {17446625u, 0x005d898cu},
    {12372273u, 0x0041b8e4u},
};

static const uint8 boz_touch_joystick_atlas_header[BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE] = {
    0x00, 0x20, 0x00, 0x10, 0x00, 0xbe, 0x32, 0x9b, 0x61, 0x0c, 0x43, 0x24, 0x00, 0x00,
    0x06, 0x00, 0x10, 0x00, 0x10, 0x05, 0x00, 0x10, 0x00, 0x04, 0x00, 0x02, 0x00, 0x08,
};

static BozTouchJoystickLayoutState boz_touch_joystick_layout_states[BOZ_TOUCH_JOYSTICK_LAYOUT_STATE_COUNT];
static uint32 boz_touch_joystick_layout_state_next;

static const BozFilePatchRect boz_touch_joystick_atlas_file_hide_rects[] = {
    {0, 0, 257, 236},
    {257, 0, 92, 72},
    {625, 431, 80, 80},
};

static int boz_file_basename_is(const char *source_name, const char *expected_name) {
  if (!source_name || !source_name[0] || !expected_name) {
    return 0;
  }

  const char *base = source_name;
  const char *slash = strrchr(base, '/');
  const char *backslash = strrchr(base, '\\');
  if (slash && (!backslash || slash > backslash)) {
    base = slash + 1;
  } else if (backslash) {
    base = backslash + 1;
  }

  return strcasecmp(base, expected_name) == 0;
}

static void boz_apply_menu_swf_patches(const S3eVitaFileReadEvent *event, const BozMenuSwfPatchSpan *patches, size_t patch_count) {
  if (event->file_size != (int64)BOZ_MENU_SWF_SIZE || !boz_file_basename_is(event->source_name, BOZ_MENU_SWF_NAME)) {
    return;
  }

  uint64_t range_start = (uint64_t)event->start_pos;
  uint64_t range_end = range_start + (uint64_t)event->bytes_read;
  if (range_end < range_start) {
    return;
  }

  for (size_t i = 0; i < patch_count; i++) {
    const BozMenuSwfPatchSpan *patch = &patches[i];
    uint64_t patch_start = patch->offset;
    uint64_t patch_end = patch_start + patch->size;
    if (range_end <= patch_start || range_start >= patch_end) {
      continue;
    }

    uint64_t copy_start = range_start > patch_start ? range_start : patch_start;
    uint64_t copy_end = range_end < patch_end ? range_end : patch_end;
    size_t patch_offset = (size_t)(copy_start - patch_start);
    size_t buffer_offset = (size_t)(copy_start - range_start);
    size_t copy_size = (size_t)(copy_end - copy_start);
    const uint8_t *target = (const uint8_t *)event->buffer + buffer_offset;
    if (memcmp(target, patch->original + patch_offset, copy_size) != 0) {
      return;
    }
  }

  for (size_t i = 0; i < patch_count; i++) {
    const BozMenuSwfPatchSpan *patch = &patches[i];
    uint64_t patch_start = patch->offset;
    uint64_t patch_end = patch_start + patch->size;
    if (range_end <= patch_start || range_start >= patch_end) {
      continue;
    }

    uint64_t copy_start = range_start > patch_start ? range_start : patch_start;
    uint64_t copy_end = range_end < patch_end ? range_end : patch_end;
    size_t patch_offset = (size_t)(copy_start - patch_start);
    size_t buffer_offset = (size_t)(copy_start - range_start);
    size_t copy_size = (size_t)(copy_end - copy_start);
    uint8_t *target = (uint8_t *)event->buffer + buffer_offset;
    memcpy(target, patch->replacement + patch_offset, copy_size);
  }
}

static void boz_patch_cotd_character_selector_swf(const S3eVitaFileReadEvent *event) {
  boz_apply_menu_swf_patches(event, boz_menu_swf_cotd_cast_patches, sizeof(boz_menu_swf_cotd_cast_patches) / sizeof(boz_menu_swf_cotd_cast_patches[0]));
}

static void boz_patch_play_online_label_swf(const S3eVitaFileReadEvent *event) {
  boz_apply_menu_swf_patches(event, boz_menu_swf_play_online_patches,
                             sizeof(boz_menu_swf_play_online_patches) / sizeof(boz_menu_swf_play_online_patches[0]));
}

static const BozTouchJoystickAtlasLayout *boz_touch_joystick_layout_for_size(int64 file_size) {
  if (file_size < 0) {
    return NULL;
  }
  size_t layout_count = sizeof(boz_touch_joystick_atlas_layouts) / sizeof(boz_touch_joystick_atlas_layouts[0]);
  for (size_t i = 0; i < layout_count; i++) {
    uint64 atlas_size = (uint64)BOZ_TOUCH_JOYSTICK_ATLAS_HEIGHT * (uint64)BOZ_TOUCH_JOYSTICK_ATLAS_PITCH;
    if ((uint64)file_size == boz_touch_joystick_atlas_layouts[i].file_size &&
        boz_touch_joystick_atlas_layouts[i].atlas_offset >= BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE &&
        boz_touch_joystick_atlas_layouts[i].atlas_offset <= (uint64)file_size &&
        atlas_size <= (uint64)file_size - boz_touch_joystick_atlas_layouts[i].atlas_offset) {
      return &boz_touch_joystick_atlas_layouts[i];
    }
  }
  return NULL;
}

static BozTouchJoystickLayoutState *boz_touch_joystick_layout_state(uint32 file_id, uint64 atlas_offset) {
  if (!file_id) {
    return NULL;
  }
  for (size_t i = 0; i < BOZ_TOUCH_JOYSTICK_LAYOUT_STATE_COUNT; i++) {
    if (boz_touch_joystick_layout_states[i].file_id == file_id) {
      return &boz_touch_joystick_layout_states[i];
    }
  }

  BozTouchJoystickLayoutState *state = &boz_touch_joystick_layout_states[boz_touch_joystick_layout_state_next];
  boz_touch_joystick_layout_state_next = (boz_touch_joystick_layout_state_next + 1u) % BOZ_TOUCH_JOYSTICK_LAYOUT_STATE_COUNT;
  memset(state, 0, sizeof(*state));
  state->file_id = file_id;
  state->atlas_offset = atlas_offset;
  return state;
}

static void boz_touch_joystick_collect_header(BozTouchJoystickLayoutState *state, const S3eVitaFileReadEvent *event) {
  if (!state || state->header_checked || state->atlas_offset < BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE) {
    return;
  }

  uint64 range_start = (uint64)event->start_pos;
  uint64 range_end = range_start + (uint64)event->bytes_read;
  if (range_end < range_start) {
    return;
  }
  uint64 header_start = state->atlas_offset - BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE;
  uint64 header_end = state->atlas_offset;
  if (range_end <= header_start || range_start >= header_end) {
    return;
  }

  uint64 copy_start = range_start > header_start ? range_start : header_start;
  uint64 copy_end = range_end < header_end ? range_end : header_end;
  const uint8 *data = (const uint8 *)event->buffer;
  for (uint64 offset = copy_start; offset < copy_end; offset++) {
    uint32 header_index = (uint32)(offset - header_start);
    state->header[header_index] = data[offset - range_start];
    state->header_seen_mask |= (uint32)1u << header_index;
  }

  const uint32 complete_mask = ((uint32)1u << BOZ_TOUCH_JOYSTICK_ATLAS_HEADER_SIZE) - 1u;
  if (state->header_seen_mask == complete_mask) {
    state->header_checked = 1;
    state->header_valid = memcmp(state->header, boz_touch_joystick_atlas_header, sizeof(state->header)) == 0;
  }
}

void boz_resource_overlay_after_file_read(const S3eVitaFileReadEvent *event) {
  if (!event || !event->buffer || event->bytes_read == 0 || event->start_pos < 0) {
    return;
  }

  boz_patch_play_online_label_swf(event);
  if (boz_cotd_original_cast_enabled()) {
    boz_patch_cotd_character_selector_swf(event);
  }

  if (!boz_s3e_hide_onscreen_joysticks_enabled() || !boz_s3e_xperia_play_controls_enabled() ||
      !boz_file_basename_is(event->source_name, BOZ_TOUCH_JOYSTICK_GROUP_NAME)) {
    return;
  }

  const BozTouchJoystickAtlasLayout *layout = boz_touch_joystick_layout_for_size(event->file_size);
  if (!layout) {
    return;
  }
  BozTouchJoystickLayoutState *state = boz_touch_joystick_layout_state(event->file_id, layout->atlas_offset);
  boz_touch_joystick_collect_header(state, event);
  if (!state || !state->header_valid) {
    return;
  }

  uint64_t range_start = (uint64_t)event->start_pos;
  uint64_t range_end = range_start + (uint64_t)event->bytes_read;
  if (range_end < range_start) {
    return;
  }

  uint64_t atlas_end = layout->atlas_offset + ((uint64_t)BOZ_TOUCH_JOYSTICK_ATLAS_HEIGHT * (uint64_t)BOZ_TOUCH_JOYSTICK_ATLAS_PITCH);
  if (range_end <= layout->atlas_offset || range_start >= atlas_end) {
    return;
  }

  uint8 *data = (uint8 *)event->buffer;
  size_t rect_count = sizeof(boz_touch_joystick_atlas_file_hide_rects) / sizeof(boz_touch_joystick_atlas_file_hide_rects[0]);
  for (size_t rect_index = 0; rect_index < rect_count; rect_index++) {
    const BozFilePatchRect *rect = &boz_touch_joystick_atlas_file_hide_rects[rect_index];
    uint32 end_y = rect->y + rect->height;
    uint32 end_x = rect->x + rect->width;
    if (end_y > BOZ_TOUCH_JOYSTICK_ATLAS_HEIGHT || end_x > BOZ_TOUCH_JOYSTICK_ATLAS_WIDTH) {
      continue;
    }

    for (uint32 y = rect->y; y < end_y; y++) {
      for (uint32 x = rect->x; x < end_x; x++) {
        uint64_t byte_offset = layout->atlas_offset + ((uint64_t)y * BOZ_TOUCH_JOYSTICK_ATLAS_PITCH) + ((uint64_t)x * 2u);
        if (byte_offset >= range_start && byte_offset < range_end) {
          data[byte_offset - range_start] &= 0xf0u;
        }
      }
    }
  }
}
