/* =============================================================
   main.c – FuelWatch
   AppMessage handling, window stack, tile chunk reassembly.
   ============================================================= */

#include <pebble.h>
#include "station.h"
#include "list_window.h"
#include "map_window.h"

/* ----------------------------------------------------------
   Global app state
---------------------------------------------------------- */
static AppState s_state;

AppState *app_state_get(void) {
  return &s_state;
}

/* Tile reassembly buffer — malloced on first chunk, freed after
   bitmap is created in map_window.c */
static uint8_t *s_tile_buf      = NULL;
static size_t   s_tile_buf_size = 0;
static size_t   s_tile_received = 0;
static int      s_tile_chunks_n = 0;

void tile_buf_free(void) {
  if (s_tile_buf) {
    free(s_tile_buf);
    s_tile_buf      = NULL;
    s_tile_buf_size = 0;
    s_tile_received = 0;
    s_tile_chunks_n = 0;
  }
}

/* 30 stations worst case is 2939 B; 4096 leaves margin and the
   watch reports a maximum of 8200 B, so the request is granted. */
#define INBOX_SIZE  4096
#define OUTBOX_SIZE  256

/* ----------------------------------------------------------
   Parse station line
   Format: name|address|dist_m|fuel_mills|lat_e6|lon_e6
   The ANWB id is deliberately not sent: it is unused on the
   watch and Belgian ids contain the pipe delimiter.
---------------------------------------------------------- */
static bool parse_station_line(char *line, Station *out) {
  char *p   = line;
  char *sep;
  int field = 0;

  while (field < 6) {
    sep = strchr(p, '|');
    if (sep) *sep = '\0';
    switch (field) {
      case 0: strncpy(out->name,    p, STATION_NAME_LEN - 1);
              out->name[STATION_NAME_LEN - 1] = '\0';    break;
      case 1: strncpy(out->address, p, STATION_ADDR_LEN - 1);
              out->address[STATION_ADDR_LEN - 1] = '\0';  break;
      case 2: out->dist_m     = (uint32_t)atoi(p); break;
      case 3: out->fuel_mills = (uint16_t)atoi(p); break;
      case 4: out->lat_e6     = (int32_t) atoi(p); break;
      case 5: out->lon_e6     = (int32_t) atoi(p); break;
    }
    field++;
    if (!sep) break;
    p = sep + 1;
  }
  return (field == 6);
}

static void parse_stations_payload(const char *payload) {
  APP_LOG(APP_LOG_LEVEL_DEBUG, "Payload length: %d", (int)strlen(payload));
  char *buf = malloc(strlen(payload) + 1);
  if (!buf) return;
  strcpy(buf, payload);
  s_state.count = 0;
  char *p = buf;
  while (p && *p && s_state.count < MAX_STATIONS) {
    char *nl = strchr(p, '\n');
    if (nl) *nl = '\0';
    Station st;
    memset(&st, 0, sizeof(st));
    if (parse_station_line(p, &st)) s_state.stations[s_state.count++] = st;
    p = nl ? nl + 1 : NULL;
  }
  free(buf);
  APP_LOG(APP_LOG_LEVEL_INFO, "Parsed %d stations", s_state.count);
}

/* ----------------------------------------------------------
   Send map request to phone
   Includes screen dimensions, selected station, B&W flag
---------------------------------------------------------- */
void send_map_request(void) {
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) != APP_MSG_OK) return;
  dict_write_int16(out, MESSAGE_KEY_MapRequest,  1);
  dict_write_int16(out, MESSAGE_KEY_MapScreenW,  s_state.screen_w);
  dict_write_int16(out, MESSAGE_KEY_MapScreenH,  s_state.screen_h);
  dict_write_int16(out, MESSAGE_KEY_MapSelected, s_state.selected_index);
  /* Header height — JS sizes the tile bitmap from this */
  dict_write_int16(out, MESSAGE_KEY_MapPadTop,  MAP_PAD_TOP);
#ifdef PBL_COLOR
  dict_write_int16(out, MESSAGE_KEY_MapBW, 0);
#else
  dict_write_int16(out, MESSAGE_KEY_MapBW, 1);
#endif
  app_message_outbox_send();
  APP_LOG(APP_LOG_LEVEL_INFO, "Map request sent (sel=%d, %dx%d, bw=%d)",
          s_state.selected_index, s_state.screen_w, s_state.screen_h,
#ifdef PBL_COLOR
          0);
#else
          1);
#endif
}

/* ----------------------------------------------------------
   Fuel type parser
---------------------------------------------------------- */
static uint8_t parse_fuel_type(const char *str) {
  if (!str)                      return FUEL_E10;
  if (strcmp(str, "E5")     == 0) return FUEL_E5;
  if (strcmp(str, "DIESEL") == 0) return FUEL_DIESEL;
  if (strcmp(str, "LPG")    == 0) return FUEL_LPG;
  return FUEL_E10;
}

/* ----------------------------------------------------------
   Dark mode parser
   Clay sends a toggle as a boolean, which reaches us as an
   integer tuple of whatever width PebbleKit chose, so go by the
   tuple's own length rather than assuming one.
---------------------------------------------------------- */
static uint8_t parse_dark_mode(Tuple *t) {
  if (!t) return 0;
  if (t->type == TUPLE_CSTRING) {
    const char *v = t->value->cstring;
    if (!v) return 0;
    return (v[0] == '1' || v[0] == 't' || v[0] == 'T' ||
            v[0] == 'y' || v[0] == 'Y') ? 1 : 0;
  }
  switch (t->length) {
    case 1:  return t->value->uint8  ? 1 : 0;
    case 2:  return t->value->uint16 ? 1 : 0;
    default: return t->value->int32  ? 1 : 0;
  }
}

/* ----------------------------------------------------------
   AppMessage callbacks
---------------------------------------------------------- */
static void inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *status_t    = dict_find(iter, MESSAGE_KEY_STATUS);
  Tuple *stations_t  = dict_find(iter, MESSAGE_KEY_STATION);
  Tuple *lat_t       = dict_find(iter, MESSAGE_KEY_OWN_LAT);
  Tuple *lon_t       = dict_find(iter, MESSAGE_KEY_OWN_LON);
  Tuple *fuel_type_t = dict_find(iter, MESSAGE_KEY_FuelType);
  Tuple *dark_mode_t = dict_find(iter, MESSAGE_KEY_DarkMode);
  Tuple *chunk_i_t   = dict_find(iter, MESSAGE_KEY_TileChunkI);
  Tuple *chunk_n_t   = dict_find(iter, MESSAGE_KEY_TileChunkN);
  Tuple *tile_data_t = dict_find(iter, MESSAGE_KEY_TileData);

  /* --- Tile chunk --- */
  if (tile_data_t) {
    int chunk_i = chunk_i_t ? (int)chunk_i_t->value->int32 : 0;
    int chunk_n = chunk_n_t ? (int)chunk_n_t->value->int32 : 0;

    /* chunk_n == 0 means tile fetch failed — hide loading */
    if (chunk_n == 0) {
      APP_LOG(APP_LOG_LEVEL_WARNING, "Tile fetch failed on phone side");
      map_window_tile_failed();
      return;
    }

    uint8_t *data = tile_data_t->value->data;
    uint16_t dlen = tile_data_t->length;

    /* First chunk: allocate buffer */
    if (chunk_i == 0) {
      tile_buf_free();
      /* Exact size from header bytes if available */
      size_t exact = (size_t)chunk_n * IMG_CHUNK_BYTES;
      if (dlen >= 5) {
        int w = (data[0] << 8) | data[1];
        int h = (data[2] << 8) | data[3];
        int bw = data[4];
        size_t px_bytes = bw ? ((size_t)((w + 7) / 8) * h)
                             : ((size_t)w * h);
        size_t calc = 21 + px_bytes;
        if (calc > 0 && calc <= TILE_BUF_MAX) exact = calc;
      }
      s_tile_buf      = malloc(exact);
      s_tile_buf_size = s_tile_buf ? exact : 0;
      s_tile_chunks_n = chunk_n;
      s_tile_received = 0;
      if (!s_tile_buf) {
        APP_LOG(APP_LOG_LEVEL_ERROR, "Tile buf malloc failed (%d bytes)", (int)exact);
        return;
      }
    }

    if (s_tile_buf && s_tile_received + dlen <= s_tile_buf_size) {
      memcpy(s_tile_buf + s_tile_received, data, dlen);
      s_tile_received += dlen;
    }

    APP_LOG(APP_LOG_LEVEL_DEBUG, "Tile chunk %d/%d (%d bytes)", chunk_i, chunk_n, dlen);

    /* Last chunk: hand buffer to map window */
    if (chunk_i + 1 >= chunk_n) {
      APP_LOG(APP_LOG_LEVEL_INFO, "Tile complete: %d bytes", (int)s_tile_received);
      map_window_tile_arrived(s_tile_buf, s_tile_received);
      /* map_window takes ownership — null our pointer, don't free */
      s_tile_buf      = NULL;
      s_tile_buf_size = 0;
      s_tile_received = 0;
    }
    return;
  }

  /* --- Settings update (from Clay) ---
     Clay pushes every setting together on save, and station data
     carries none of these keys, so this branch cannot be reached by
     an ordinary refresh and cannot loop. */
  if ((fuel_type_t && fuel_type_t->type == TUPLE_CSTRING) || dark_mode_t) {
    if (fuel_type_t && fuel_type_t->type == TUPLE_CSTRING) {
      s_state.fuel_type = parse_fuel_type(fuel_type_t->value->cstring);
      /* Remember it on the watch: the phone only pushes FuelType when
         the user saves settings, so without this the header label
         would fall back to E10 on every relaunch while the prices
         stayed correct. */
      persist_write_int(PERSIST_KEY_FUEL_TYPE, (int32_t)s_state.fuel_type);
    }
    if (dark_mode_t) {
      s_state.dark_mode = parse_dark_mode(dark_mode_t);
      persist_write_int(PERSIST_KEY_DARK_MODE, (int32_t)s_state.dark_mode);
    }
    APP_LOG(APP_LOG_LEVEL_INFO, "Settings saved, fuel type: %d, dark: %d",
            s_state.fuel_type, s_state.dark_mode);
    list_window_theme_changed();
    /* Whatever is on top repaints itself from the new palette */
    Window *top = window_stack_get_top_window();
    if (top) layer_mark_dirty(window_get_root_layer(top));
    list_window_data_arrived();
    /* Always re-request: this message only arrives when the user saves
       settings, and the station count is applied phone-side, so we
       cannot tell from here whether it changed. Station data no longer
       carries FuelType, so this cannot loop. */
    DictionaryIterator *out;
    if (app_message_outbox_begin(&out) == APP_MSG_OK) {
      dict_write_uint8(out, MESSAGE_KEY_STATUS, 0);
      app_message_outbox_send();
    }
    return;
  }

  /* --- Station data --- */
  if (!status_t) return;
  s_state.status = (uint8_t)status_t->value->int32;
  APP_LOG(APP_LOG_LEVEL_DEBUG, "Status: %d", s_state.status);

  if (s_state.status == STATUS_OK) {
    if (lat_t) s_state.own_lat_e6 = lat_t->value->int32;
    if (lon_t) s_state.own_lon_e6 = lon_t->value->int32;
    if (stations_t && stations_t->type == TUPLE_CSTRING)
      parse_stations_payload(stations_t->value->cstring);
  }
  list_window_data_arrived();
}

static void inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "Inbox dropped: %d", (int)reason);
}
static void outbox_failed(DictionaryIterator *iter,
                          AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "Outbox failed: %d", (int)reason);
}

/* ----------------------------------------------------------
   App lifecycle
---------------------------------------------------------- */
static void init(void) {
  memset(&s_state, 0, sizeof(s_state));
  s_state.status    = STATUS_ERROR;
  /* Restore the fuel type chosen in settings. The phone keeps its own
     copy in localStorage, but it only sends it to the watch on a save,
     so the watch has to remember it across launches itself. */
  s_state.fuel_type = persist_exists(PERSIST_KEY_FUEL_TYPE)
                    ? (uint8_t)persist_read_int(PERSIST_KEY_FUEL_TYPE)
                    : FUEL_E10;
  /* Same for the palette: the phone only sends DarkMode on a save */
  s_state.dark_mode = persist_exists(PERSIST_KEY_DARK_MODE)
                    ? (persist_read_int(PERSIST_KEY_DARK_MODE) ? 1 : 0)
                    : 0;
#ifdef PBL_PLATFORM_EMERY
  s_state.screen_w  = 200;
  s_state.screen_h  = 228;
#else
  s_state.screen_w  = 144;
  s_state.screen_h  = 168;
#endif

  app_message_register_inbox_received(inbox_received);
  app_message_register_inbox_dropped(inbox_dropped);
  app_message_register_outbox_failed(outbox_failed);
  /* Ask for INBOX_SIZE but never more than the system will grant, so a
     refused buffer shows up in the log instead of truncating silently */
  uint32_t inbox_max = app_message_inbox_size_maximum();
  uint32_t inbox     = INBOX_SIZE < inbox_max ? INBOX_SIZE : inbox_max;
  AppMessageResult open_res = app_message_open(inbox, OUTBOX_SIZE);
  APP_LOG(APP_LOG_LEVEL_INFO, "AppMessage inbox %d (max %d) result %d",
          (int)inbox, (int)inbox_max, (int)open_res);

  list_window_push();
}

static void deinit(void) {
  tile_buf_free();
  list_window_destroy();
}

int main(void) {
  init();
  app_event_loop();
  deinit();
  return 0;
}