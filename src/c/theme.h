#pragma once
#include <pebble.h>
#include "station.h"

/* =============================================================
   theme.h – light / dark palette for FuelWatch

   Every window asks for colours by ROLE rather than by name, so
   the single dark_mode flag in AppState flips the whole app.
   Light mode reproduces exactly the colours the app shipped
   with; dark mode is its mirror.

   Colour names beyond black and white exist only on the colour
   platforms, so each accessor keeps its own #ifdef PBL_COLOR
   rather than relying on a name that will not compile on
   Diorite or Flint.
   ============================================================= */

static inline bool theme_dark(void) {
  return app_state_get()->dark_mode != 0;
}

/* --- Surfaces ----------------------------------------------- */

/* Page background */
static inline GColor theme_bg(void) {
  return theme_dark() ? GColorBlack : GColorWhite;
}

/* Body text and line art on that background */
static inline GColor theme_fg(void) {
  return theme_dark() ? GColorWhite : GColorBlack;
}

/* --- Title bar ----------------------------------------------
   The blue bar is the app's signature and reads well against
   both a white and a black page, so it does not change with the
   mode. On the 1-bit platforms it is a solid block, which means
   that in dark mode it is the same colour as the page: the rule
   below is what keeps the two apart.
------------------------------------------------------------- */
static inline GColor theme_header_bg(void) {
#ifdef PBL_COLOR
  return GColorCobaltBlue;
#else
  return GColorBlack;
#endif
}

static inline GColor theme_header_fg(void) {
  return GColorWhite;
}

/* 1px rule under the title bar. In light mode it separates the
   bar from a selected first row (same blue); in dark mode it is
   also the only thing dividing the bar from the page on 1-bit
   screens, so it has to be the inverse of the page. */
static inline GColor theme_header_rule(void) {
  return theme_dark() ? GColorWhite : GColorBlack;
}

/* --- Detail ------------------------------------------------- */

/* Hairlines between rows and above value blocks */
static inline GColor theme_separator(void) {
#ifdef PBL_COLOR
  return theme_dark() ? GColorDarkGray : GColorLightGray;
#else
  return theme_fg();
#endif
}

/* De-emphasised text, e.g. the "3/10" position counter */
static inline GColor theme_muted(void) {
#ifdef PBL_COLOR
  return theme_dark() ? GColorLightGray : GColorDarkGray;
#else
  return theme_fg();
#endif
}

/* --- List selection -----------------------------------------
   On the colour platforms the highlight is the signature blue in
   both modes. On the 1-bit platforms it is a straight inversion
   of the page, which is the only contrast available there.
------------------------------------------------------------- */
static inline GColor theme_sel_bg(void) {
#ifdef PBL_COLOR
  return GColorCobaltBlue;
#else
  return theme_fg();
#endif
}

static inline GColor theme_sel_fg(void) {
#ifdef PBL_COLOR
  return GColorWhite;
#else
  return theme_bg();
#endif
}

/* --- Map / gauge accents ------------------------------------ */

/* The selected station's dot */
static inline GColor theme_marker(void) {
#ifdef PBL_COLOR
  return GColorCobaltBlue;
#else
  return theme_fg();
#endif
}

/* Own position crosshair, gauge needle, reserve arc */
static inline GColor theme_alert(void) {
#ifdef PBL_COLOR
  return GColorRed;
#else
  return theme_fg();
#endif
}