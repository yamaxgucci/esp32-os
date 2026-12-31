/* Made by mkres.py; do not edit. */
#ifndef GLIDE_RES_H
#define GLIDE_RES_H
#include "mo.h"
extern const mo_font_t f_clock, f_title, f_body, f_small;
enum {
    IC_APPS, IC_GEAR, IC_CHIP, IC_NOTE, IC_PAD, IC_TERM, IC_GLOBE, IC_BACK, IC_PLUS, IC_MINUS, IC_CUBE, IC_WATCH, ICONS
};
/* 26 and 60 pixels */
extern const mo_mask_t g_icon[ICONS][2];
#endif
