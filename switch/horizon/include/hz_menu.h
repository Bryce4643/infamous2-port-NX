#pragma once
/* The in-game graphics menu (hz_menu.c): L+R+ZL+ZR opens and closes it. Its own thread reads the
 * controller, changes settings live (ps3_settings.h appliers, else the environment) and lays out the
 * text; the renderer (engine/libs/video/vk_switch_fps.inc) draws that text over the picture. While it
 * is open the game gets a neutral pad (cellPad's g_pad_overlay_open) and frame generation pauses. */
#include <stdint.h>

enum { HZ_MENU_COLS = 46, HZ_MENU_ROWS = 30 };
enum { HZ_MENU_NORMAL, HZ_MENU_HEADER, HZ_MENU_SELECTED, HZ_MENU_EDITING, HZ_MENU_TITLE, HZ_MENU_HINT };

typedef struct {
    int open;                                   /* 0 = nothing to draw */
    int rows;                                   /* lines in use */
    char text[HZ_MENU_ROWS][HZ_MENU_COLS + 1];  /* upper case ASCII 32..95 */
    uint8_t style[HZ_MENU_ROWS];
} hz_menu_view;

void hz_menu_start(void);
/* Copies the current text (a consistent snapshot). Returns view->open. */
int hz_menu_copy(hz_menu_view *view);
/* Nonzero while the menu is on screen: frame generation holds off. */
int hz_menu_visible(void);
/* The upper-left FPS counter (HZ_FPS_HUD; the menu's "FPS counter" item). */
int hz_menu_hud_on(void);
