#include <pebble.h>
#include <ctype.h>
#include <string.h>
#include "config.h"

// Module types
typedef enum {
  MODULE_EMPTY = 0,
  MODULE_DATE = 1,
  MODULE_WEATHER = 2,
  MODULE_TIME = 3,
  MODULE_STATS = 4,
  MODULE_CALENDAR = 5,
  MODULE_PHONE = 6,
  MODULE_HEART = 7
} ModuleType;

// Data the phone supplies, sent to it as the RequestData bitmask. Must match
// the sources in src/pkjs/index.js.
#define DATA_WEATHER  (1 << 0)
#define DATA_CALENDAR (1 << 1)
#define DATA_PHONE    (1 << 2)

// Persistence keys
#define PERSIST_KEY_Q1_MODULE 100
#define PERSIST_KEY_Q2_MODULE 101
#define PERSIST_KEY_Q3_MODULE 102
#define PERSIST_KEY_Q4_MODULE 103
#define PERSIST_KEY_Q1_BACKGROUND 104
#define PERSIST_KEY_Q2_BACKGROUND 105
#define PERSIST_KEY_Q3_BACKGROUND 106
#define PERSIST_KEY_Q4_BACKGROUND 107
#define PERSIST_KEY_Q1_COLOR 108
#define PERSIST_KEY_Q2_COLOR 109
#define PERSIST_KEY_Q3_COLOR 110
#define PERSIST_KEY_Q4_COLOR 111
#define PERSIST_KEY_Q1_AUTO_TEXT 112
#define PERSIST_KEY_Q2_AUTO_TEXT 113
#define PERSIST_KEY_Q3_AUTO_TEXT 114
#define PERSIST_KEY_Q4_AUTO_TEXT 115
#define PERSIST_KEY_Q1_TEXT_COLOR 116
#define PERSIST_KEY_Q2_TEXT_COLOR 117
#define PERSIST_KEY_Q3_TEXT_COLOR 118
#define PERSIST_KEY_Q4_TEXT_COLOR 119
#define PERSIST_KEY_ALT_WEATHER_LAYOUT 120
#define PERSIST_KEY_USE_CELSIUS 121

// UI Elements
static Window *s_main_window;
static Layer *s_background_layer;

// Quadrant 1 - Date (Top Left)
static TextLayer *s_day_name_layer;
static TextLayer *s_day_number_layer;
static TextLayer *s_month_name_layer;

// Quadrant 2 - Weather (Top Right)
static BitmapLayer *s_weather_icon_layer;
static GBitmap *s_weather_icon;
static TextLayer *s_temperature_layer;
static TextLayer *s_weather_condition_layer;

// Quadrant 3 - Time (Bottom Left)
static TextLayer *s_hour_layer;
static TextLayer *s_minute_layer;

// Quadrant 4 - Stats (Bottom Right)
static BitmapLayer *s_battery_icon_layer;
static GBitmap *s_battery_icon;
static TextLayer *s_battery_text_layer;
static Layer *s_divider_layer;
static TextLayer *s_steps_count_layer;
static TextLayer *s_steps_label_layer;

// Data buffers
static char s_day_name_buffer[4];
static char s_day_number_buffer[3];
static char s_month_name_buffer[4];
static char s_temperature_buffer[8];
static char s_hour_buffer[3];
static char s_minute_buffer[3];
static char s_battery_buffer[6];
static char s_steps_buffer[12];
static char s_weather_condition_buffer[16];

// Settings
static bool s_use_celsius = false;
static bool s_alt_weather_layout = false;
static int s_current_temperature = 0;
static bool s_has_temperature = false;
static int s_current_icon_id = -1;

// Next calendar event. With no start time, the title holds a message instead.
static time_t s_event_start = 0;
static bool s_event_all_day = false;
static char s_event_title[48] = "--";

// Phone battery percentage (-1 = unknown) and when it was last reported
static int s_phone_battery = -1;
static time_t s_phone_battery_time = 0;

// Heart rate in beats per minute (0 = no reading)
static int s_heart_rate = 0;
static time_t s_heart_rate_time = 0;

// Retries left for a data request the phone did not receive
#define REQUEST_RETRIES 3
static int s_request_retries = REQUEST_RETRIES;

// Module assignments for each quadrant
static ModuleType s_quadrant_modules[4] = {
  MODULE_DATE,    // Q1 default
  MODULE_WEATHER, // Q2 default
  MODULE_TIME,    // Q3 default
  MODULE_STATS    // Q4 default
};

// Background state for each quadrant (true = light gray, false = white)
static bool s_quadrant_backgrounds[4] = {
  false,  // Q1 default: white
  true,   // Q2 default: light gray
  true,   // Q3 default: light gray
  false   // Q4 default: white
};

// Color values for each quadrant (stored as 32-bit integer in ARGB8 format)
static GColor s_quadrant_colors[4];

// Auto text color enabled for each quadrant (true = auto, false = manual)
static bool s_auto_text_color[4] = {
  true,  // Q1 default: auto
  true,  // Q2 default: auto
  true,  // Q3 default: auto
  true   // Q4 default: auto
};

// Custom text color for each quadrant (when auto is disabled)
static GColor s_custom_text_color[4];

// Screen bounds, captured when the main window loads
static GRect s_bounds;

#ifdef PBL_COLOR
static inline uint8_t prv_expand_component(uint8_t value) {
  return value * 85; // Map 2-bit component (0-3) to 0-255 range
}

static uint8_t prv_calculate_brightness(GColor color) {
  uint8_t red = prv_expand_component((color.argb >> 4) & 0x3);
  uint8_t green = prv_expand_component((color.argb >> 2) & 0x3);
  uint8_t blue = prv_expand_component(color.argb & 0x3);
  return (uint8_t)((red * 299 + green * 587 + blue * 114) / 1000);
}
#endif

// Determine text color for a quadrant based on background and settings
static GColor get_text_color_for_quadrant(int quadrant) {
  GColor result = GColorBlack;
  bool auto_mode = s_auto_text_color[quadrant];
  
  if (!auto_mode) {
    result = s_custom_text_color[quadrant];
    APP_LOG(APP_LOG_LEVEL_DEBUG, "TextColor q%d manual -> 0x%02X", quadrant + 1, result.argb);
    return result;
  }
  
#ifdef PBL_COLOR
  if (s_quadrant_backgrounds[quadrant]) {
    GColor bg_color = s_quadrant_colors[quadrant];
    uint8_t brightness = prv_calculate_brightness(bg_color);
    APP_LOG(APP_LOG_LEVEL_DEBUG, "TextColor q%d auto bg=0x%02X brightness=%d", quadrant + 1, bg_color.argb, brightness);
    if (brightness < 128) {
      result = GColorWhite;  // Dark background, use white text
    }
  } else {
    APP_LOG(APP_LOG_LEVEL_DEBUG, "TextColor q%d auto bg disabled", quadrant + 1);
  }
#else
  APP_LOG(APP_LOG_LEVEL_DEBUG, "TextColor q%d auto (B&W) -> black", quadrant + 1);
#endif
  
  APP_LOG(APP_LOG_LEVEL_DEBUG, "TextColor q%d auto result 0x%02X", quadrant + 1, result.argb);
  return result;
}

// Per-platform layouts. All module positions are relative to the quadrant's
// content box (see get_content_rect).
#if defined(PBL_PLATFORM_EMERY) || defined(PBL_ROUND)
// Pebble Time 2 (200x228) and Pebble Round 2 (260x260): 100x114 content boxes
// with larger fonts and icons

#define FONT_DAY_NAME     FONT_KEY_GOTHIC_24_BOLD
#define FONT_DAY_NUMBER   FONT_KEY_ROBOTO_BOLD_SUBSET_49
#define FONT_MONTH_NAME   FONT_KEY_GOTHIC_24_BOLD
#define FONT_TEMPERATURE  FONT_KEY_GOTHIC_28_BOLD
#define FONT_CONDITION    FONT_KEY_GOTHIC_28_BOLD
#define FONT_TIME         FONT_KEY_ROBOTO_BOLD_SUBSET_49
#define FONT_BATTERY      FONT_KEY_GOTHIC_24_BOLD
#define FONT_STEPS_COUNT  FONT_KEY_GOTHIC_28_BOLD
#define FONT_STEPS_LABEL  FONT_KEY_GOTHIC_18

static const GRect DATE_LAYOUTS[3] = {
  {{0, 2}, {100, 30}},   // day name
  {{0, 26}, {100, 58}},  // day number
  {{0, 80}, {100, 30}}   // month name
};

static const GRect WEATHER_LAYOUTS_DEFAULT[3] = {
  {{30, 4}, {40, 40}},   // icon (centered: 100/2 - 40/2 = 30)
  {{0, 42}, {100, 34}},  // temperature
  {{0, 74}, {100, 34}}   // condition
};

static const GRect WEATHER_LAYOUTS_ALT[3] = {
  {{14, 4}, {72, 72}},   // icon (centered: 100/2 - 72/2 = 14)
  {{0, 72}, {100, 34}},  // temperature
  {{0, 114}, {100, 0}}   // condition (hidden)
};

static const GRect TIME_LAYOUTS[] = {
  {{0, -6}, {100, 57}},  // Hour label
  {{0, 48}, {100, 57}}   // Minute label
};

static const GRect STATS_LAYOUTS[5] = {
  {{14, 12}, {22, 22}},  // battery icon
  {{38, 6}, {62, 30}},   // battery text (offset from icon)
  {{0, 48}, {100, 34}},  // steps count
  {{0, 82}, {100, 24}}   // steps label
};

#define FONT_HEADER         FONT_KEY_GOTHIC_18_BOLD
#define FONT_EVENT_TIME     FONT_KEY_GOTHIC_24_BOLD
#define FONT_EVENT_TITLE    FONT_KEY_GOTHIC_24
#define FONT_PHONE_PERCENT  FONT_KEY_BITHAM_30_BLACK
#define FONT_HEART_RATE     FONT_KEY_ROBOTO_BOLD_SUBSET_49

static const GRect HEADER_LAYOUT = {{0, 5}, {100, 22}};
static const GRect EVENT_TIME_LAYOUT = {{0, 22}, {100, 28}};
static const GRect EVENT_TITLE_LAYOUT = {{3, 50}, {94, 54}};
static const GRect PHONE_PERCENT_LAYOUT = {{0, 28}, {100, 36}};
static const GRect PHONE_BAR_LAYOUT = {{20, 74}, {60, 22}};
static const GRect HEART_ICON_LAYOUT = {{38, 10}, {24, 22}};
static const GRect HEART_RATE_LAYOUT = {{0, 28}, {100, 54}};
static const GRect HEART_LABEL_LAYOUT = {{0, 84}, {100, 22}};

// Divider under the battery row: y offset and horizontal inset
#define STATS_DIVIDER_Y 44
#define STATS_DIVIDER_INSET 8

// Content box size on round displays (matches the Time 2 quadrant size)
#define ROUND_CONTENT_W 100
#define ROUND_CONTENT_H 114

#else
// Pebble Classic / Time / Time Steel / 2 / 2 Duo (144x168): 72x84 quadrants

#define FONT_DAY_NAME     FONT_KEY_GOTHIC_14
#define FONT_DAY_NUMBER   FONT_KEY_BITHAM_42_BOLD
#define FONT_MONTH_NAME   FONT_KEY_GOTHIC_14
#define FONT_TEMPERATURE  FONT_KEY_GOTHIC_28_BOLD
#define FONT_CONDITION    FONT_KEY_GOTHIC_24_BOLD
#define FONT_TIME         FONT_KEY_BITHAM_42_BOLD
#define FONT_BATTERY      FONT_KEY_GOTHIC_18_BOLD
#define FONT_STEPS_COUNT  FONT_KEY_GOTHIC_24_BOLD
#define FONT_STEPS_LABEL  FONT_KEY_GOTHIC_14

// Relative positions for DATE module (relative to quadrant origin)
static const GRect DATE_LAYOUTS[3] = {
  {{0, 0}, {72, 20}},   // day name (increased height for GOTHIC_18_BOLD)
  {{0, 15}, {72, 66}},  // day number
  {{0, 63}, {72, 77}}   // month name (moved down 1px)
};

// Relative positions for WEATHER module (relative to quadrant origin)
static const GRect WEATHER_LAYOUTS_DEFAULT[3] = {
  {{22, 2}, {28, 30}},  // icon (centered: 72/2 - 28/2 = 22)
  {{0, 30}, {72, 58}},  // temperature
  {{0, 55}, {72, 79}}   // condition
};

static const GRect WEATHER_LAYOUTS_ALT[3] = {
  {{9, 0}, {54, 54}},   // icon (centered: 72/2 - 54/2 = 9)
  {{0, 45}, {72, 30}},  // temperature (moved up to 45)
  {{0, 84}, {72, 0}}    // condition (hidden)
};

// Relative positions for TIME module (relative to quadrant origin)
// Relative positioning templates for each module type
static const GRect TIME_LAYOUTS[] = {
  {{0, 0}, {72, 42}},   // Hour label
  {{0, 34}, {72, 70}}   // Minute label (5px gap from hour)
};

// Relative positions for STATS module (relative to quadrant origin)
static const GRect STATS_LAYOUTS[5] = {
  {{14, 8}, {16, 24}},   // battery icon (moved up 2px to align with text)
  {{32, 7}, {40, 29}},   // battery text (offset from icon)
  {{0, 34}, {72, 61}},   // steps count
  {{0, 60}, {72, 76}}    // steps label
};

#define FONT_HEADER         FONT_KEY_GOTHIC_14_BOLD
#define FONT_EVENT_TIME     FONT_KEY_GOTHIC_18_BOLD
#define FONT_EVENT_TITLE    FONT_KEY_GOTHIC_18
#define FONT_PHONE_PERCENT  FONT_KEY_GOTHIC_28_BOLD
#define FONT_HEART_RATE     FONT_KEY_BITHAM_30_BLACK

static const GRect HEADER_LAYOUT = {{0, 2}, {72, 16}};
static const GRect EVENT_TIME_LAYOUT = {{0, 16}, {72, 20}};
static const GRect EVENT_TITLE_LAYOUT = {{2, 37}, {68, 40}};
static const GRect PHONE_PERCENT_LAYOUT = {{0, 16}, {72, 32}};
static const GRect PHONE_BAR_LAYOUT = {{14, 54}, {44, 17}};
static const GRect HEART_ICON_LAYOUT = {{27, 8}, {18, 16}};
static const GRect HEART_RATE_LAYOUT = {{0, 25}, {72, 34}};
static const GRect HEART_LABEL_LAYOUT = {{0, 61}, {72, 16}};

#define STATS_DIVIDER_Y 32
#define STATS_DIVIDER_INSET 6

#endif

// Full screen area of a quadrant (Q1 top left .. Q4 bottom right)
static GRect get_quadrant_rect(int quadrant) {
  int16_t half_w = s_bounds.size.w / 2;
  int16_t half_h = s_bounds.size.h / 2;
  return GRect((quadrant % 2) * half_w, (quadrant / 2) * half_h, half_w, half_h);
}

// Area of a quadrant that module content is laid out in
static GRect get_content_rect(int quadrant) {
#if defined(PBL_ROUND)
  // Boxes meet at the center of the circular display. Module content is
  // centered in its box, so the box's outer corner (which extends past the
  // circle) stays empty and nothing visible is clipped.
  int16_t center_x = s_bounds.size.w / 2;
  int16_t center_y = s_bounds.size.h / 2;
  return GRect((quadrant % 2) ? center_x : center_x - ROUND_CONTENT_W,
               (quadrant / 2) ? center_y : center_y - ROUND_CONTENT_H,
               ROUND_CONTENT_W, ROUND_CONTENT_H);
#else
  return get_quadrant_rect(quadrant);
#endif
}

static bool is_module_used(ModuleType module) {
  for (int q = 0; q < 4; q++) {
    if (s_quadrant_modules[q] == module) return true;
  }
  return false;
}

static GRect offset_rect(GRect rect, GPoint origin) {
  rect.origin.x += origin.x;
  rect.origin.y += origin.y;
  return rect;
}

static void draw_centered_text(GContext *ctx, const char *text, const char *font_key, GRect box) {
  graphics_draw_text(ctx, text, fonts_get_system_font(font_key), box,
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
}

// Small text needs a heavier font on the dithered gray of B&W Pebbles
static const char *legible_font(int quadrant, const char *font_key) {
#ifndef PBL_COLOR
  if (s_quadrant_backgrounds[quadrant]) return FONT_KEY_GOTHIC_18_BOLD;
#endif
  return font_key;
}

static void draw_header(GContext *ctx, const char *text, int quadrant, GRect box) {
  const char *font_key = legible_font(quadrant, FONT_HEADER);
#ifndef PBL_COLOR
  if (s_quadrant_backgrounds[quadrant]) {
    // The heavier font is 4px taller
    box.origin.y -= 4;
    box.size.h += 4;
  }
#endif
  draw_centered_text(ctx, text, font_key, box);
}

// CALENDAR module: day, start time and name of the next event
static void draw_calendar_module(GContext *ctx, int quadrant, GPoint origin) {
  GRect title_box = EVENT_TITLE_LAYOUT;
#if defined(PBL_ROUND)
  // The lower quadrants narrow towards the bottom of the circle, so keep the
  // title close to the center line there
  if (quadrant >= 2) {
    title_box.size.w = 80;
    title_box.origin.x = (quadrant == 2) ? ROUND_CONTENT_W - 83 : 3;
  }
#endif

  if (s_event_start == 0) {
    draw_header(ctx, "EVENTS", quadrant, offset_rect(HEADER_LAYOUT, origin));
    title_box.size.h += title_box.origin.y - EVENT_TIME_LAYOUT.origin.y;
    title_box.origin.y = EVENT_TIME_LAYOUT.origin.y;
    draw_centered_text(ctx, s_event_title, legible_font(quadrant, FONT_EVENT_TITLE), offset_rect(title_box, origin));
    return;
  }

  char day[12];
  time_t now = time(NULL);
  struct tm today = *localtime(&now);
  struct tm event = *localtime(&s_event_start);
  if ((event.tm_yday == today.tm_yday && event.tm_year == today.tm_year) || s_event_start < now) {
    snprintf(day, sizeof(day), "TODAY");
  } else {
    // A weekday name is only clear for the next six days
    bool this_week = s_event_start - now < 6 * SECONDS_PER_DAY;
    strftime(day, sizeof(day), this_week ? "%a" : "%b %e", &event);
    for (int i = 0; day[i]; i++) {
      day[i] = toupper((unsigned char)day[i]);
    }
  }
  draw_header(ctx, day, quadrant, offset_rect(HEADER_LAYOUT, origin));

  char start[12];
  if (s_event_all_day) {
    snprintf(start, sizeof(start), "All day");
  } else {
    strftime(start, sizeof(start), clock_is_24h_style() ? "%H:%M" : "%I:%M %p", &event);
  }
  draw_centered_text(ctx, start[0] == '0' && !clock_is_24h_style() ? start + 1 : start,
                     FONT_EVENT_TIME, offset_rect(EVENT_TIME_LAYOUT, origin));
  draw_centered_text(ctx, s_event_title, legible_font(quadrant, FONT_EVENT_TITLE), offset_rect(title_box, origin));
}

// PHONE module: battery percentage and a matching battery bar
static void draw_phone_module(GContext *ctx, int quadrant, GPoint origin) {
  // The phone reports at least every 30 minutes, so an older value means it
  // is out of reach
  bool known = s_phone_battery >= 0 && time(NULL) - s_phone_battery_time < 45 * SECONDS_PER_MINUTE;
  char percent[16];
  if (known) {
    snprintf(percent, sizeof(percent), "%d%%", s_phone_battery);
  } else {
    snprintf(percent, sizeof(percent), "--");
  }
  draw_header(ctx, "PHONE", quadrant, offset_rect(HEADER_LAYOUT, origin));
  draw_centered_text(ctx, percent, FONT_PHONE_PERCENT, offset_rect(PHONE_PERCENT_LAYOUT, origin));

  GRect bar = offset_rect(PHONE_BAR_LAYOUT, origin);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_round_rect(ctx, bar, 3);
  graphics_draw_round_rect(ctx, grect_crop(bar, 1), 2);
  graphics_fill_rect(ctx, GRect(bar.origin.x + bar.size.w, bar.origin.y + bar.size.h / 3,
                                3, bar.size.h - 2 * (bar.size.h / 3)), 0, GCornerNone);
  if (known) {
    GRect level = grect_crop(bar, 4);
    level.size.w = level.size.w * s_phone_battery / 100;
    graphics_fill_rect(ctx, level, 0, GCornerNone);
  }
}

// HEART module: beats per minute from the watch's own sensor
static void draw_heart_module(GContext *ctx, int quadrant, GPoint origin) {
  GRect icon = offset_rect(HEART_ICON_LAYOUT, origin);
  int16_t radius = icon.size.w / 4;
  int16_t lobe_y = icon.origin.y + radius;
  int16_t center_x = icon.origin.x + icon.size.w / 2;
  graphics_fill_circle(ctx, GPoint(center_x - radius, lobe_y), radius);
  graphics_fill_circle(ctx, GPoint(center_x + radius, lobe_y), radius);
  // Below the two lobes, narrow to a point one row at a time
  int16_t point_h = icon.size.h - radius;
  graphics_context_set_stroke_width(ctx, 1);
  for (int16_t y = 0; y < point_h; y++) {
    int16_t half_w = 2 * radius * (point_h - y) / point_h;
    graphics_draw_line(ctx, GPoint(center_x - half_w, lobe_y + y), GPoint(center_x + half_w, lobe_y + y));
  }

  GRect rate_box = offset_rect(HEART_RATE_LAYOUT, origin);
  if (s_heart_rate > 0) {
    char rate[12];
    snprintf(rate, sizeof(rate), "%d", s_heart_rate);
    draw_centered_text(ctx, rate, FONT_HEART_RATE, rate_box);
  } else {
    // The large number font has no dash
    draw_centered_text(ctx, "--", FONT_KEY_GOTHIC_28_BOLD, rate_box);
  }
  draw_header(ctx, "BPM", quadrant, offset_rect(HEART_LABEL_LAYOUT, origin));
}

// Background layer update procedure
static void background_layer_update_proc(Layer *layer, GContext *ctx) {
  // Fill quadrant backgrounds based on settings
  for (int q = 0; q < 4; q++) {
    GColor color;
    
#ifdef PBL_COLOR
    // On color platforms, use custom color if background is enabled
    color = s_quadrant_backgrounds[q] ? s_quadrant_colors[q] : GColorWhite;
#else
    // On B&W platforms, use light gray or white
    color = s_quadrant_backgrounds[q] ? GColorLightGray : GColorWhite;
#endif
    
    graphics_context_set_fill_color(ctx, color);
    graphics_fill_rect(ctx, get_quadrant_rect(q), 0, GCornerNone);
  }
  
  // Draw grid lines
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 1);
  
  int16_t mid_x = s_bounds.size.w / 2;
  int16_t mid_y = s_bounds.size.h / 2;
  
  // Vertical line through the center
  graphics_draw_line(ctx, GPoint(mid_x, 0), GPoint(mid_x, s_bounds.size.h));
  
  // Horizontal line through the center
  graphics_draw_line(ctx, GPoint(0, mid_y), GPoint(s_bounds.size.w, mid_y));

  // Modules without layers of their own
  for (int q = 0; q < 4; q++) {
    ModuleType module = s_quadrant_modules[q];
    if (module < MODULE_CALENDAR) continue;

    GColor color = get_text_color_for_quadrant(q);
    graphics_context_set_text_color(ctx, color);
    graphics_context_set_stroke_color(ctx, color);
    graphics_context_set_fill_color(ctx, color);

    GPoint origin = get_content_rect(q).origin;
    if (module == MODULE_CALENDAR) {
      draw_calendar_module(ctx, q, origin);
    } else if (module == MODULE_PHONE) {
      draw_phone_module(ctx, q, origin);
    } else {
      draw_heart_module(ctx, q, origin);
    }
  }
}
  
// Divider layer for the STATS module
static void divider_layer_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_draw_line(ctx, GPoint(STATS_DIVIDER_INSET, STATS_DIVIDER_Y),
                     GPoint(bounds.size.w - STATS_DIVIDER_INSET, STATS_DIVIDER_Y)); // Relative to layer position
}

// Update fonts based on platform and background state
static void update_fonts_for_background() {
#ifndef PBL_COLOR
  // On B&W Pebbles, increase font sizes when backgrounds are enabled
  // Find which quadrant has DATE module
  int date_quadrant = -1;
  int stats_quadrant = -1;
  
  for (int q = 0; q < 4; q++) {
    if (s_quadrant_modules[q] == MODULE_DATE) date_quadrant = q;
    if (s_quadrant_modules[q] == MODULE_STATS) stats_quadrant = q;
  }
  
  // Update DATE fonts if background is enabled for that quadrant
  if (date_quadrant >= 0 && s_quadrant_backgrounds[date_quadrant]) {
    text_layer_set_font(s_day_name_layer, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
    text_layer_set_font(s_month_name_layer, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  } else {
    text_layer_set_font(s_day_name_layer, fonts_get_system_font(FONT_KEY_GOTHIC_14));
    text_layer_set_font(s_month_name_layer, fonts_get_system_font(FONT_KEY_GOTHIC_14));
  }
  
  // Update STATS fonts if background is enabled for that quadrant
  if (stats_quadrant >= 0 && s_quadrant_backgrounds[stats_quadrant]) {
    text_layer_set_font(s_steps_count_layer, fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD));
    text_layer_set_font(s_steps_label_layer, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  } else {
    text_layer_set_font(s_steps_count_layer, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD));
    text_layer_set_font(s_steps_label_layer, fonts_get_system_font(FONT_KEY_GOTHIC_14));
  }
#endif
}

// Update text colors for all modules based on quadrant assignments
static void update_text_colors() {
  for (int q = 0; q < 4; q++) {
    GColor text_color = get_text_color_for_quadrant(q);
    ModuleType module = s_quadrant_modules[q];
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Applying text color 0x%02X to quadrant %d module %d", text_color.argb, q + 1, module);
    
    switch (module) {
      case MODULE_DATE:
        text_layer_set_text_color(s_day_name_layer, text_color);
        text_layer_set_text_color(s_day_number_layer, text_color);
        text_layer_set_text_color(s_month_name_layer, text_color);
        break;
        
      case MODULE_WEATHER:
        text_layer_set_text_color(s_temperature_layer, text_color);
        text_layer_set_text_color(s_weather_condition_layer, text_color);
        break;
        
      case MODULE_TIME:
        text_layer_set_text_color(s_hour_layer, text_color);
        text_layer_set_text_color(s_minute_layer, text_color);
        break;
        
      case MODULE_STATS:
        text_layer_set_text_color(s_battery_text_layer, text_color);
        text_layer_set_text_color(s_steps_count_layer, text_color);
        text_layer_set_text_color(s_steps_label_layer, text_color);
        break;
        
      case MODULE_EMPTY:
      default:
        break;
    }
  }
}

// Reposition layers based on module assignments
static void reposition_layers() {
  for (int q = 0; q < 4; q++) {
    GRect content = get_content_rect(q);
    GPoint origin = content.origin;
    ModuleType module = s_quadrant_modules[q];
    
    switch (module) {
      case MODULE_DATE:
        layer_set_frame(text_layer_get_layer(s_day_name_layer), 
          GRect(origin.x + DATE_LAYOUTS[0].origin.x, origin.y + DATE_LAYOUTS[0].origin.y,
                DATE_LAYOUTS[0].size.w, DATE_LAYOUTS[0].size.h));
        layer_set_frame(text_layer_get_layer(s_day_number_layer),
          GRect(origin.x + DATE_LAYOUTS[1].origin.x, origin.y + DATE_LAYOUTS[1].origin.y,
                DATE_LAYOUTS[1].size.w, DATE_LAYOUTS[1].size.h));
        layer_set_frame(text_layer_get_layer(s_month_name_layer),
          GRect(origin.x + DATE_LAYOUTS[2].origin.x, origin.y + DATE_LAYOUTS[2].origin.y,
                DATE_LAYOUTS[2].size.w, DATE_LAYOUTS[2].size.h));
        layer_set_hidden(text_layer_get_layer(s_day_name_layer), false);
        layer_set_hidden(text_layer_get_layer(s_day_number_layer), false);
        layer_set_hidden(text_layer_get_layer(s_month_name_layer), false);
        break;
        
      case MODULE_WEATHER: {
        const GRect *layout = s_alt_weather_layout ? WEATHER_LAYOUTS_ALT : WEATHER_LAYOUTS_DEFAULT;
        layer_set_frame(bitmap_layer_get_layer(s_weather_icon_layer),
          GRect(origin.x + layout[0].origin.x, origin.y + layout[0].origin.y,
                layout[0].size.w, layout[0].size.h));
        layer_set_frame(text_layer_get_layer(s_temperature_layer),
          GRect(origin.x + layout[1].origin.x, origin.y + layout[1].origin.y,
                layout[1].size.w, layout[1].size.h));
        layer_set_frame(text_layer_get_layer(s_weather_condition_layer),
          GRect(origin.x + layout[2].origin.x, origin.y + layout[2].origin.y,
                layout[2].size.w, layout[2].size.h));
        layer_set_hidden(bitmap_layer_get_layer(s_weather_icon_layer), false);
        layer_set_hidden(text_layer_get_layer(s_temperature_layer), false);
        layer_set_hidden(text_layer_get_layer(s_weather_condition_layer), false);
        break;
      }
        
      case MODULE_TIME:
        layer_set_frame(text_layer_get_layer(s_hour_layer),
          GRect(origin.x + TIME_LAYOUTS[0].origin.x, origin.y + TIME_LAYOUTS[0].origin.y,
                TIME_LAYOUTS[0].size.w, TIME_LAYOUTS[0].size.h));
        layer_set_frame(text_layer_get_layer(s_minute_layer),
          GRect(origin.x + TIME_LAYOUTS[1].origin.x, origin.y + TIME_LAYOUTS[1].origin.y,
                TIME_LAYOUTS[1].size.w, TIME_LAYOUTS[1].size.h));
        layer_set_hidden(text_layer_get_layer(s_hour_layer), false);
        layer_set_hidden(text_layer_get_layer(s_minute_layer), false);
        break;
        
      case MODULE_STATS:
        layer_set_frame(bitmap_layer_get_layer(s_battery_icon_layer),
          GRect(origin.x + STATS_LAYOUTS[0].origin.x, origin.y + STATS_LAYOUTS[0].origin.y,
                STATS_LAYOUTS[0].size.w, STATS_LAYOUTS[0].size.h));
        layer_set_frame(text_layer_get_layer(s_battery_text_layer),
          GRect(origin.x + STATS_LAYOUTS[1].origin.x, origin.y + STATS_LAYOUTS[1].origin.y,
                STATS_LAYOUTS[1].size.w, STATS_LAYOUTS[1].size.h));
        layer_set_frame(text_layer_get_layer(s_steps_count_layer),
          GRect(origin.x + STATS_LAYOUTS[2].origin.x, origin.y + STATS_LAYOUTS[2].origin.y,
                STATS_LAYOUTS[2].size.w, STATS_LAYOUTS[2].size.h));
        layer_set_frame(text_layer_get_layer(s_steps_label_layer),
          GRect(origin.x + STATS_LAYOUTS[3].origin.x, origin.y + STATS_LAYOUTS[3].origin.y,
                STATS_LAYOUTS[3].size.w, STATS_LAYOUTS[3].size.h));
        layer_set_frame(s_divider_layer,
          content);
        layer_set_hidden(bitmap_layer_get_layer(s_battery_icon_layer), false);
        layer_set_hidden(text_layer_get_layer(s_battery_text_layer), false);
        layer_set_hidden(text_layer_get_layer(s_steps_count_layer), false);
        layer_set_hidden(text_layer_get_layer(s_steps_label_layer), false);
        layer_set_hidden(s_divider_layer, false);
        break;
        
      case MODULE_EMPTY:
      default:
        // Hide all layers for empty quadrant
        break;
    }
  }
  
  // Hide layers not assigned to any quadrant
  bool date_assigned = false, weather_assigned = false, time_assigned = false, stats_assigned = false;
  for (int q = 0; q < 4; q++) {
    if (s_quadrant_modules[q] == MODULE_DATE) date_assigned = true;
    if (s_quadrant_modules[q] == MODULE_WEATHER) weather_assigned = true;
    if (s_quadrant_modules[q] == MODULE_TIME) time_assigned = true;
    if (s_quadrant_modules[q] == MODULE_STATS) stats_assigned = true;
  }
  
  if (!date_assigned) {
    layer_set_hidden(text_layer_get_layer(s_day_name_layer), true);
    layer_set_hidden(text_layer_get_layer(s_day_number_layer), true);
    layer_set_hidden(text_layer_get_layer(s_month_name_layer), true);
  }
  if (!weather_assigned) {
    layer_set_hidden(bitmap_layer_get_layer(s_weather_icon_layer), true);
    layer_set_hidden(text_layer_get_layer(s_temperature_layer), true);
    layer_set_hidden(text_layer_get_layer(s_weather_condition_layer), true);
  }
  if (!time_assigned) {
    layer_set_hidden(text_layer_get_layer(s_hour_layer), true);
    layer_set_hidden(text_layer_get_layer(s_minute_layer), true);
  }
  if (!stats_assigned) {
    layer_set_hidden(bitmap_layer_get_layer(s_battery_icon_layer), true);
    layer_set_hidden(text_layer_get_layer(s_battery_text_layer), true);
    layer_set_hidden(text_layer_get_layer(s_steps_count_layer), true);
    layer_set_hidden(text_layer_get_layer(s_steps_label_layer), true);
    layer_set_hidden(s_divider_layer, true);
  }
  
  // Update fonts based on background state (B&W only)
  update_fonts_for_background();
  
  // Update text colors based on background colors
  update_text_colors();

  // The background layer draws the modules that have no layers of their own
  layer_mark_dirty(s_background_layer);
}

// Update time
static void update_time() {
  time_t temp = time(NULL);
  struct tm *tick_time = localtime(&temp);
  
  // Update time
  strftime(s_hour_buffer, sizeof(s_hour_buffer), clock_is_24h_style() ? "%H" : "%I", tick_time);
  strftime(s_minute_buffer, sizeof(s_minute_buffer), "%M", tick_time);
  
  // Remove leading zero for 12-hour format
  if (!clock_is_24h_style() && s_hour_buffer[0] == '0') {
    memmove(s_hour_buffer, s_hour_buffer + 1, sizeof(s_hour_buffer) - 1);
  }
  
  text_layer_set_text(s_hour_layer, s_hour_buffer);
  text_layer_set_text(s_minute_layer, s_minute_buffer);
  
  // Update date
  strftime(s_day_name_buffer, sizeof(s_day_name_buffer), "%a", tick_time);
  strftime(s_day_number_buffer, sizeof(s_day_number_buffer), "%e", tick_time);
  strftime(s_month_name_buffer, sizeof(s_month_name_buffer), "%b", tick_time);

  // Remove the leading space %e pads single-digit days with
  if (s_day_number_buffer[0] == ' ') {
    memmove(s_day_number_buffer, s_day_number_buffer + 1, sizeof(s_day_number_buffer) - 1);
  }

  // Convert to uppercase
  for (int i = 0; s_day_name_buffer[i]; i++) {
    s_day_name_buffer[i] = toupper((unsigned char)s_day_name_buffer[i]);
  }
  for (int i = 0; s_month_name_buffer[i]; i++) {
    s_month_name_buffer[i] = toupper((unsigned char)s_month_name_buffer[i]);
  }
  
  text_layer_set_text(s_day_name_layer, s_day_name_buffer);
  text_layer_set_text(s_day_number_layer, s_day_number_buffer);
  text_layer_set_text(s_month_name_layer, s_month_name_buffer);
}

// Update battery
static void update_battery() {
  BatteryChargeState battery_state = battery_state_service_peek();
  snprintf(s_battery_buffer, sizeof(s_battery_buffer), "%d%%", battery_state.charge_percent);
  text_layer_set_text(s_battery_text_layer, s_battery_buffer);
  
  // Update battery icon based on charge level and charging state
  if (s_battery_icon) {
    gbitmap_destroy(s_battery_icon);
  }
  
  uint32_t resource_id;
  if (battery_state.is_charging) {
    resource_id = RESOURCE_ID_ICON_BATTERY_CHARGING;
  } else if (battery_state.charge_percent >= 75) {
    resource_id = RESOURCE_ID_ICON_BATTERY_FULL;
  } else if (battery_state.charge_percent >= 40) {
    resource_id = RESOURCE_ID_ICON_BATTERY_MEDIUM;
  } else if (battery_state.charge_percent >= 15) {
    resource_id = RESOURCE_ID_ICON_BATTERY_LOW;
  } else {
    resource_id = RESOURCE_ID_ICON_BATTERY_EMPTY;
  }
  
  s_battery_icon = gbitmap_create_with_resource(resource_id);
  bitmap_layer_set_bitmap(s_battery_icon_layer, s_battery_icon);
}

// Update steps using Health API
static void update_steps() {
  // Check if Health service is available
  HealthMetric metric = HealthMetricStepCount;
  time_t start = time_start_of_today();
  time_t end = time(NULL);
  
  // Check if the metric is available
  HealthServiceAccessibilityMask mask = health_service_metric_accessible(metric, start, end);
  
  if (mask & HealthServiceAccessibilityMaskAvailable) {
    // Data is available
    int steps = (int)health_service_sum_today(metric);
    snprintf(s_steps_buffer, sizeof(s_steps_buffer), "%d", steps);
  } else {
    // Data not available
    snprintf(s_steps_buffer, sizeof(s_steps_buffer), "--");
  }
  
  text_layer_set_text(s_steps_count_layer, s_steps_buffer);
}

// Read the latest heart rate; it stays 0 on watches without a sensor
static void update_heart_rate() {
#if defined(PBL_HEALTH)
  int rate = (int)health_service_peek_current_value(HealthMetricHeartRateBPM);
  if (rate > 0) {
    s_heart_rate_time = time(NULL);
  } else if (time(NULL) - s_heart_rate_time < 30 * SECONDS_PER_MINUTE) {
    // The sensor only runs now and then, so keep the last reading for a while
    return;
  }
  if (rate != s_heart_rate) {
    s_heart_rate = rate;
    layer_mark_dirty(s_background_layer);
  }
#endif
}

// Health event handler
static void health_handler(HealthEventType event, void *context) {
#if defined(PBL_HEALTH)
  if (event == HealthEventSignificantUpdate || event == HealthEventHeartRateUpdate) {
    update_heart_rate();
  }
#endif
  // Update step count when health data changes
  if (event == HealthEventSignificantUpdate || event == HealthEventMovementUpdate) {
    update_steps();
  }
}

// Update weather - will be updated via AppMessage
// Update weather - will be updated via AppMessage
static void update_weather() {
  // Placeholder - will be updated from phone
  snprintf(s_temperature_buffer, sizeof(s_temperature_buffer), "--°");
  text_layer_set_text(s_temperature_layer, s_temperature_buffer);
  text_layer_set_text(s_weather_condition_layer, "--");
}

// Ask the phone for the data the chosen modules show. The phone only reads what
// is asked for, so calendar access is never requested without that module.
static void request_phone_data() {
  int data = (is_module_used(MODULE_WEATHER) ? DATA_WEATHER : 0) |
             (is_module_used(MODULE_CALENDAR) ? DATA_CALENDAR : 0) |
             (is_module_used(MODULE_PHONE) ? DATA_PHONE : 0);
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) == APP_MSG_OK) {
    dict_write_uint8(iter, MESSAGE_KEY_RequestData, data);
    app_message_outbox_send();
  }
}

// Tick handler
static void tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  update_time();
  
  update_heart_rate();

  // Refresh phone data every 30 minutes, and move on to the next calendar event
  // once the current one is 5 minutes in
  bool event_started = is_module_used(MODULE_CALENDAR) && s_event_start != 0 && !s_event_all_day &&
                       time(NULL) >= s_event_start + 5 * SECONDS_PER_MINUTE;
  if (tick_time->tm_min % 30 == 0 || (event_started && tick_time->tm_min % 5 == 0)) {
    request_phone_data();
    // Also redraws the event's day after midnight and an outdated phone battery
    layer_mark_dirty(s_background_layer);
  }
}

// Battery callback
static void battery_callback(BatteryChargeState charge_state) {
  update_battery();
}

static uint32_t get_resource_id_for_weather_icon(int icon_id) {
  if (s_alt_weather_layout) {
    switch(icon_id) {
      case 0: return RESOURCE_ID_ICON_WEATHER_SUNNY_ALT;
      case 1: return RESOURCE_ID_ICON_WEATHER_PARTLY_CLOUDY_ALT;
      case 2: return RESOURCE_ID_ICON_WEATHER_CLOUDY_ALT;
      case 3: return RESOURCE_ID_ICON_WEATHER_LIGHT_RAIN_ALT;
      case 4: return RESOURCE_ID_ICON_WEATHER_HEAVY_RAIN_ALT;
      case 5: return RESOURCE_ID_ICON_WEATHER_LIGHT_SNOW_ALT;
      case 6: return RESOURCE_ID_ICON_WEATHER_HEAVY_SNOW_ALT;
      case 7: return RESOURCE_ID_ICON_WEATHER_RAIN_SNOW_ALT;
      case 8: return RESOURCE_ID_ICON_WEATHER_CLEAR_NIGHT_ALT;
      case 9: return RESOURCE_ID_ICON_WEATHER_NIGHT_PARTLY_CLOUDY_ALT;
      case 10: return RESOURCE_ID_ICON_WEATHER_NIGHT_CLOUDY_ALT;
      case 11: return RESOURCE_ID_ICON_WEATHER_NIGHT_LIGHT_RAIN_ALT;
      case 12: return RESOURCE_ID_ICON_WEATHER_NIGHT_HEAVY_RAIN_ALT;
      case 13: return RESOURCE_ID_ICON_WEATHER_NIGHT_LIGHT_SNOW_ALT;
      case 14: return RESOURCE_ID_ICON_WEATHER_NIGHT_HEAVY_SNOW_ALT;
      case 15: return RESOURCE_ID_ICON_WEATHER_NIGHT_RAIN_SNOW_ALT;
      default: return RESOURCE_ID_ICON_WEATHER_GENERIC_ALT;
    }
  } else {
    switch(icon_id) {
      case 0: return RESOURCE_ID_ICON_WEATHER_SUNNY;
      case 1: return RESOURCE_ID_ICON_WEATHER_PARTLY_CLOUDY;
      case 2: return RESOURCE_ID_ICON_WEATHER_CLOUDY;
      case 3: return RESOURCE_ID_ICON_WEATHER_LIGHT_RAIN;
      case 4: return RESOURCE_ID_ICON_WEATHER_HEAVY_RAIN;
      case 5: return RESOURCE_ID_ICON_WEATHER_LIGHT_SNOW;
      case 6: return RESOURCE_ID_ICON_WEATHER_HEAVY_SNOW;
      case 7: return RESOURCE_ID_ICON_WEATHER_RAIN_SNOW;
      case 8: return RESOURCE_ID_ICON_WEATHER_CLEAR_NIGHT;
      case 9: return RESOURCE_ID_ICON_WEATHER_NIGHT_PARTLY_CLOUDY;
      case 10: return RESOURCE_ID_ICON_WEATHER_NIGHT_CLOUDY;
      case 11: return RESOURCE_ID_ICON_WEATHER_NIGHT_LIGHT_RAIN;
      case 12: return RESOURCE_ID_ICON_WEATHER_NIGHT_HEAVY_RAIN;
      case 13: return RESOURCE_ID_ICON_WEATHER_NIGHT_LIGHT_SNOW;
      case 14: return RESOURCE_ID_ICON_WEATHER_NIGHT_HEAVY_SNOW;
      case 15: return RESOURCE_ID_ICON_WEATHER_NIGHT_RAIN_SNOW;
      default: return RESOURCE_ID_ICON_WEATHER_GENERIC;
    }
  }
}

// Show the stored Fahrenheit temperature in the user's chosen unit
static void update_temperature_display() {
  int display_temp = s_current_temperature;
  char unit = 'F';
  if (s_use_celsius) {
    // Convert Fahrenheit to Celsius, rounding to the nearest degree
    int scaled = (s_current_temperature - 32) * 5;
    display_temp = (scaled >= 0 ? scaled + 4 : scaled - 4) / 9;
    unit = 'C';
  }
  snprintf(s_temperature_buffer, sizeof(s_temperature_buffer), "%d°%c", display_temp, unit);
  text_layer_set_text(s_temperature_layer, s_temperature_buffer);
}

// Module choice from a settings tuple. Clay sends dropdown values as strings
// ("1"), while our own phone code sends them as integers.
static ModuleType module_from_tuple(const Tuple *tuple) {
  int value = tuple->type == TUPLE_CSTRING ? atoi(tuple->value->cstring) : (int)tuple->value->int32;
  return (value >= MODULE_EMPTY && value <= MODULE_HEART) ? (ModuleType)value : MODULE_EMPTY;
}

// Inbox received callback
static void inbox_received_callback(DictionaryIterator *iterator, void *context) {
  APP_LOG(APP_LOG_LEVEL_DEBUG, "=== inbox_received_callback START ===");
  
  // Read weather data from phone
  Tuple *temp_tuple = dict_find(iterator, MESSAGE_KEY_Temperature);
  Tuple *icon_tuple = dict_find(iterator, MESSAGE_KEY_WeatherIcon);
  Tuple *condition_tuple = dict_find(iterator, MESSAGE_KEY_Condition);
  
  if (temp_tuple) {
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Temperature (Fahrenheit): %d", (int)temp_tuple->value->int32);
    s_current_temperature = (int)temp_tuple->value->int32;
    s_has_temperature = true;
    update_temperature_display();
  } else {
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Temperature tuple not found");
  }
  
  if (condition_tuple) {
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Condition: %s", condition_tuple->value->cstring);
    snprintf(s_weather_condition_buffer, sizeof(s_weather_condition_buffer), "%s", condition_tuple->value->cstring);
    text_layer_set_text(s_weather_condition_layer, s_weather_condition_buffer);
  } else {
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Condition tuple not found");
  }
  
  if (icon_tuple) {
    // Update weather icon
    if (s_weather_icon) {
      gbitmap_destroy(s_weather_icon);
    }
    
    int icon_id = (int)icon_tuple->value->int32;
    s_current_icon_id = icon_id;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Weather icon ID: %d", icon_id);
    uint32_t resource_id = get_resource_id_for_weather_icon(icon_id);
    
    s_weather_icon = gbitmap_create_with_resource(resource_id);
    bitmap_layer_set_bitmap(s_weather_icon_layer, s_weather_icon);
  } else {
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Icon tuple not found");
  }
  
  // Read the next calendar event
  Tuple *event_start_tuple = dict_find(iterator, MESSAGE_KEY_EventStart);
  Tuple *event_all_day_tuple = dict_find(iterator, MESSAGE_KEY_EventAllDay);
  Tuple *event_title_tuple = dict_find(iterator, MESSAGE_KEY_EventTitle);
  if (event_start_tuple && event_all_day_tuple && event_title_tuple) {
    s_event_start = (time_t)event_start_tuple->value->int32;
    s_event_all_day = event_all_day_tuple->value->int32 == 1;
    snprintf(s_event_title, sizeof(s_event_title), "%s", event_title_tuple->value->cstring);
    layer_mark_dirty(s_background_layer);
  }
  
  // Read the phone's battery level
  Tuple *phone_battery_tuple = dict_find(iterator, MESSAGE_KEY_PhoneBattery);
  if (phone_battery_tuple) {
    s_phone_battery = (int)phone_battery_tuple->value->int32;
    s_phone_battery_time = time(NULL);
    layer_mark_dirty(s_background_layer);
  }
  
  // Read settings
  Tuple *temp_unit_tuple = dict_find(iterator, MESSAGE_KEY_TemperatureUnit);
  if (temp_unit_tuple) {
    s_use_celsius = temp_unit_tuple->value->int32 == 1;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Received TemperatureUnit: %d, setting s_use_celsius to: %d", (int)temp_unit_tuple->value->int32, s_use_celsius);
    // Persist this setting so it survives app restarts
    persist_write_bool(PERSIST_KEY_USE_CELSIUS, s_use_celsius);
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Persisted s_use_celsius: %d", s_use_celsius);
    
    // If we have temperature data, update display with conversion
    if (s_has_temperature) {
      update_temperature_display();
    }
  }
  
  // Read quadrant module assignments
  Tuple *q1_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant1Module);
  Tuple *q2_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant2Module);
  Tuple *q3_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant3Module);
  Tuple *q4_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant4Module);
  
  bool layout_changed = false;

  // Read Alt Weather Layout setting
  Tuple *alt_layout_tuple = dict_find(iterator, MESSAGE_KEY_AltWeatherLayout);
  if (alt_layout_tuple) {
    bool new_layout = alt_layout_tuple->value->int32 == 1;
    if (s_alt_weather_layout != new_layout) {
      s_alt_weather_layout = new_layout;
      persist_write_bool(PERSIST_KEY_ALT_WEATHER_LAYOUT, s_alt_weather_layout);
      layout_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Alt Weather Layout changed to: %d", s_alt_weather_layout);
      
      // Force reload of weather icon with new layout
      if (s_weather_icon) {
        gbitmap_destroy(s_weather_icon);
        s_weather_icon = NULL;
      }
      
      uint32_t resource_id;
      if (s_current_icon_id >= 0) {
        resource_id = get_resource_id_for_weather_icon(s_current_icon_id);
        APP_LOG(APP_LOG_LEVEL_DEBUG, "Reloading icon %d with resource %d", s_current_icon_id, (int)resource_id);
      } else {
        resource_id = s_alt_weather_layout ? RESOURCE_ID_ICON_WEATHER_GENERIC_ALT : RESOURCE_ID_ICON_WEATHER_GENERIC;
        APP_LOG(APP_LOG_LEVEL_DEBUG, "Reloading generic icon with resource %d", (int)resource_id);
      }
      
      s_weather_icon = gbitmap_create_with_resource(resource_id);
      bitmap_layer_set_bitmap(s_weather_icon_layer, s_weather_icon);
    }
  }
  
  if (q1_tuple) {
    ModuleType new_module = module_from_tuple(q1_tuple);
    if (s_quadrant_modules[0] != new_module) {
      s_quadrant_modules[0] = new_module;
      persist_write_int(PERSIST_KEY_Q1_MODULE, new_module);
      layout_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q1 Module: %d", new_module);
    }
  }
  
  if (q2_tuple) {
    ModuleType new_module = module_from_tuple(q2_tuple);
    if (s_quadrant_modules[1] != new_module) {
      s_quadrant_modules[1] = new_module;
      persist_write_int(PERSIST_KEY_Q2_MODULE, new_module);
      layout_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q2 Module: %d", new_module);
    }
  }
  
  if (q3_tuple) {
    ModuleType new_module = module_from_tuple(q3_tuple);
    if (s_quadrant_modules[2] != new_module) {
      s_quadrant_modules[2] = new_module;
      persist_write_int(PERSIST_KEY_Q3_MODULE, new_module);
      layout_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q3 Module: %d", new_module);
    }
  }
  
  if (q4_tuple) {
    ModuleType new_module = module_from_tuple(q4_tuple);
    if (s_quadrant_modules[3] != new_module) {
      s_quadrant_modules[3] = new_module;
      persist_write_int(PERSIST_KEY_Q4_MODULE, new_module);
      layout_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q4 Module: %d", new_module);
    }
  }
  
  // Reposition layers if layout changed
  if (layout_changed) {
    reposition_layers();
  }
  
  // Tell the phone what to send once it is ready, or when the modules change
  if (layout_changed || dict_find(iterator, MESSAGE_KEY_PhoneReady)) {
    request_phone_data();
  }
  
  // Read quadrant background settings
  Tuple *q1_bg_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant1Background);
  Tuple *q2_bg_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant2Background);
  Tuple *q3_bg_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant3Background);
  Tuple *q4_bg_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant4Background);
  
  bool background_changed = false;
  
  if (q1_bg_tuple) {
    bool new_bg = q1_bg_tuple->value->int32 == 1;
    if (s_quadrant_backgrounds[0] != new_bg) {
      s_quadrant_backgrounds[0] = new_bg;
      persist_write_bool(PERSIST_KEY_Q1_BACKGROUND, new_bg);
      background_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q1 Background: %d", new_bg);
    }
  }
  
  if (q2_bg_tuple) {
    bool new_bg = q2_bg_tuple->value->int32 == 1;
    if (s_quadrant_backgrounds[1] != new_bg) {
      s_quadrant_backgrounds[1] = new_bg;
      persist_write_bool(PERSIST_KEY_Q2_BACKGROUND, new_bg);
      background_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q2 Background: %d", new_bg);
    }
  }
  
  if (q3_bg_tuple) {
    bool new_bg = q3_bg_tuple->value->int32 == 1;
    if (s_quadrant_backgrounds[2] != new_bg) {
      s_quadrant_backgrounds[2] = new_bg;
      persist_write_bool(PERSIST_KEY_Q3_BACKGROUND, new_bg);
      background_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q3 Background: %d", new_bg);
    }
  }
  
  if (q4_bg_tuple) {
    bool new_bg = q4_bg_tuple->value->int32 == 1;
    if (s_quadrant_backgrounds[3] != new_bg) {
      s_quadrant_backgrounds[3] = new_bg;
      persist_write_bool(PERSIST_KEY_Q4_BACKGROUND, new_bg);
      background_changed = true;
      APP_LOG(APP_LOG_LEVEL_DEBUG, "Q4 Background: %d", new_bg);
    }
  }
  
#ifdef PBL_COLOR
  // Read quadrant color settings (color platforms only)
  Tuple *q1_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant1Color);
  Tuple *q2_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant2Color);
  Tuple *q3_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant3Color);
  Tuple *q4_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant4Color);
  
  if (q1_color_tuple) {
    s_quadrant_colors[0] = GColorFromHEX(q1_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q1_COLOR, q1_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q1 Color: 0x%x", (unsigned int)q1_color_tuple->value->int32);
  }
  
  if (q2_color_tuple) {
    s_quadrant_colors[1] = GColorFromHEX(q2_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q2_COLOR, q2_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q2 Color: 0x%x", (unsigned int)q2_color_tuple->value->int32);
  }
  
  if (q3_color_tuple) {
    s_quadrant_colors[2] = GColorFromHEX(q3_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q3_COLOR, q3_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q3 Color: 0x%x", (unsigned int)q3_color_tuple->value->int32);
  }
  
  if (q4_color_tuple) {
    s_quadrant_colors[3] = GColorFromHEX(q4_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q4_COLOR, q4_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q4 Color: 0x%x", (unsigned int)q4_color_tuple->value->int32);
  }
  
  // Read auto text color settings
  Tuple *q1_auto_text_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant1AutoTextColor);
  Tuple *q2_auto_text_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant2AutoTextColor);
  Tuple *q3_auto_text_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant3AutoTextColor);
  Tuple *q4_auto_text_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant4AutoTextColor);
  
  if (q1_auto_text_tuple) {
    s_auto_text_color[0] = (q1_auto_text_tuple->value->int32 == 1);
    persist_write_bool(PERSIST_KEY_Q1_AUTO_TEXT, s_auto_text_color[0]);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q1 Auto Text: %d", s_auto_text_color[0]);
  }
  
  if (q2_auto_text_tuple) {
    s_auto_text_color[1] = (q2_auto_text_tuple->value->int32 == 1);
    persist_write_bool(PERSIST_KEY_Q2_AUTO_TEXT, s_auto_text_color[1]);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q2 Auto Text: %d", s_auto_text_color[1]);
  }
  
  if (q3_auto_text_tuple) {
    s_auto_text_color[2] = (q3_auto_text_tuple->value->int32 == 1);
    persist_write_bool(PERSIST_KEY_Q3_AUTO_TEXT, s_auto_text_color[2]);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q3 Auto Text: %d", s_auto_text_color[2]);
  }
  
  if (q4_auto_text_tuple) {
    s_auto_text_color[3] = (q4_auto_text_tuple->value->int32 == 1);
    persist_write_bool(PERSIST_KEY_Q4_AUTO_TEXT, s_auto_text_color[3]);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q4 Auto Text: %d", s_auto_text_color[3]);
  }
  
  // Read custom text color settings
  Tuple *q1_text_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant1TextColor);
  Tuple *q2_text_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant2TextColor);
  Tuple *q3_text_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant3TextColor);
  Tuple *q4_text_color_tuple = dict_find(iterator, MESSAGE_KEY_Quadrant4TextColor);
  
  if (q1_text_color_tuple) {
    s_custom_text_color[0] = GColorFromHEX(q1_text_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q1_TEXT_COLOR, q1_text_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q1 Text Color: 0x%x", (unsigned int)q1_text_color_tuple->value->int32);
  }
  
  if (q2_text_color_tuple) {
    s_custom_text_color[1] = GColorFromHEX(q2_text_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q2_TEXT_COLOR, q2_text_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q2 Text Color: 0x%x", (unsigned int)q2_text_color_tuple->value->int32);
  }
  
  if (q3_text_color_tuple) {
    s_custom_text_color[2] = GColorFromHEX(q3_text_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q3_TEXT_COLOR, q3_text_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q3 Text Color: 0x%x", (unsigned int)q3_text_color_tuple->value->int32);
  }
  
  if (q4_text_color_tuple) {
    s_custom_text_color[3] = GColorFromHEX(q4_text_color_tuple->value->int32);
    persist_write_int(PERSIST_KEY_Q4_TEXT_COLOR, q4_text_color_tuple->value->int32);
    background_changed = true;
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Q4 Text Color: 0x%x", (unsigned int)q4_text_color_tuple->value->int32);
  }
#endif
  
  // Redraw background if changed
  if (background_changed) {
    layer_mark_dirty(s_background_layer);
    // Update fonts for B&W platforms when background changes
    update_fonts_for_background();
    // Update text colors when background changes
    update_text_colors();
  }
  
  APP_LOG(APP_LOG_LEVEL_DEBUG, "=== inbox_received_callback END ===");
}

// Inbox dropped callback
static void inbox_dropped_callback(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "Message dropped! Reason: %d", (int)reason);
}

static void retry_request(void *context) {
  request_phone_data();
}

// Outbox failed callback
static void outbox_failed_callback(DictionaryIterator *iterator, AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "Outbox send failed! Reason: %d", (int)reason);
  // Try again shortly rather than waiting for the next refresh
  if (s_request_retries > 0) {
    s_request_retries--;
    app_timer_register(3000, retry_request, NULL);
  }
}

// Outbox sent callback
static void outbox_sent_callback(DictionaryIterator *iterator, void *context) {
  APP_LOG(APP_LOG_LEVEL_DEBUG, "Outbox send success!");
  s_request_retries = REQUEST_RETRIES;
}

// Main window load
static void main_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  s_bounds = layer_get_bounds(window_layer);
  
  // Create background layer
  s_background_layer = layer_create(s_bounds);
  layer_set_update_proc(s_background_layer, background_layer_update_proc);
  layer_add_child(window_layer, s_background_layer);
  
  // QUADRANT 1 - DATE (Top Left) - centered vertically in quadrant
  s_day_name_layer = text_layer_create(GRect(0, 3, 72, 14));
  text_layer_set_background_color(s_day_name_layer, GColorClear);
  text_layer_set_text_color(s_day_name_layer, GColorBlack);
  text_layer_set_font(s_day_name_layer, fonts_get_system_font(FONT_DAY_NAME));
  text_layer_set_text_alignment(s_day_name_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_day_name_layer));
  
  s_day_number_layer = text_layer_create(GRect(0, 15, 72, 51));
  text_layer_set_background_color(s_day_number_layer, GColorClear);
  text_layer_set_text_color(s_day_number_layer, GColorBlack);
  text_layer_set_font(s_day_number_layer, fonts_get_system_font(FONT_DAY_NUMBER));
  text_layer_set_text_alignment(s_day_number_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_day_number_layer));
  
  s_month_name_layer = text_layer_create(GRect(0, 62, 72, 71));
  text_layer_set_background_color(s_month_name_layer, GColorClear);
  text_layer_set_text_color(s_month_name_layer, GColorBlack);
  text_layer_set_font(s_month_name_layer, fonts_get_system_font(FONT_MONTH_NAME));
  text_layer_set_text_alignment(s_month_name_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_month_name_layer));
  
  // QUADRANT 2 - WEATHER (Top Right) - moved up 10 pixels, removed condition text
  s_weather_icon_layer = bitmap_layer_create(GRect(81, 0, 54, 54));
  bitmap_layer_set_background_color(s_weather_icon_layer, GColorClear);
  bitmap_layer_set_compositing_mode(s_weather_icon_layer, GCompOpSet);
  s_weather_icon = gbitmap_create_with_resource(s_alt_weather_layout ? RESOURCE_ID_ICON_WEATHER_GENERIC_ALT : RESOURCE_ID_ICON_WEATHER_GENERIC);
  bitmap_layer_set_bitmap(s_weather_icon_layer, s_weather_icon);
  layer_add_child(window_layer, bitmap_layer_get_layer(s_weather_icon_layer));
  
  s_temperature_layer = text_layer_create(GRect(72, 54, 72, 30));
  text_layer_set_background_color(s_temperature_layer, GColorClear);
  text_layer_set_text_color(s_temperature_layer, GColorBlack);
  text_layer_set_font(s_temperature_layer, fonts_get_system_font(FONT_TEMPERATURE));
  text_layer_set_text_alignment(s_temperature_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_temperature_layer));
  
  s_weather_condition_layer = text_layer_create(GRect(72, 84, 72, 0));
  text_layer_set_background_color(s_weather_condition_layer, GColorClear);
  text_layer_set_text_color(s_weather_condition_layer, GColorBlack);
  text_layer_set_font(s_weather_condition_layer, fonts_get_system_font(FONT_CONDITION));
  text_layer_set_text_alignment(s_weather_condition_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_weather_condition_layer));
  
  // QUADRANT 3 - TIME (Bottom Left) - centered vertically within Q3 bounds
  s_hour_layer = text_layer_create(GRect(0, 90, 72, 126));
  text_layer_set_background_color(s_hour_layer, GColorClear);
  text_layer_set_text_color(s_hour_layer, GColorBlack);
  text_layer_set_font(s_hour_layer, fonts_get_system_font(FONT_TIME));
  text_layer_set_text_alignment(s_hour_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_hour_layer));
  
  s_minute_layer = text_layer_create(GRect(0, 128, 72, 164));
  text_layer_set_background_color(s_minute_layer, GColorClear);
  text_layer_set_text_color(s_minute_layer, GColorDarkGray);
  text_layer_set_font(s_minute_layer, fonts_get_system_font(FONT_TIME));
  text_layer_set_text_alignment(s_minute_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_minute_layer));
  
  // QUADRANT 4 - STATS (Bottom Right)
  s_battery_icon_layer = bitmap_layer_create(GRect(86, 94, 16, 16));
  bitmap_layer_set_background_color(s_battery_icon_layer, GColorClear);
  bitmap_layer_set_compositing_mode(s_battery_icon_layer, GCompOpSet);
  s_battery_icon = gbitmap_create_with_resource(RESOURCE_ID_ICON_BATTERY_FULL);
  bitmap_layer_set_bitmap(s_battery_icon_layer, s_battery_icon);
  layer_add_child(window_layer, bitmap_layer_get_layer(s_battery_icon_layer));
  
  s_battery_text_layer = text_layer_create(GRect(104, 91, 40, 105));
  text_layer_set_background_color(s_battery_text_layer, GColorClear);
  text_layer_set_text_color(s_battery_text_layer, GColorBlack);
  text_layer_set_font(s_battery_text_layer, fonts_get_system_font(FONT_BATTERY));
  text_layer_set_text_alignment(s_battery_text_layer, GTextAlignmentLeft);
  layer_add_child(window_layer, text_layer_get_layer(s_battery_text_layer));
  
  // Divider line layer
  s_divider_layer = layer_create(GRect(72, 84, 72, 84));
  layer_set_update_proc(s_divider_layer, divider_layer_update_proc);
  layer_add_child(window_layer, s_divider_layer);
  
  s_steps_count_layer = text_layer_create(GRect(72, 118, 72, 145));
  text_layer_set_background_color(s_steps_count_layer, GColorClear);
  text_layer_set_text_color(s_steps_count_layer, GColorBlack);
  text_layer_set_font(s_steps_count_layer, fonts_get_system_font(FONT_STEPS_COUNT));
  text_layer_set_text_alignment(s_steps_count_layer, GTextAlignmentCenter);
  layer_add_child(window_layer, text_layer_get_layer(s_steps_count_layer));
  
  s_steps_label_layer = text_layer_create(GRect(72, 144, 72, 160));
  text_layer_set_background_color(s_steps_label_layer, GColorClear);
  text_layer_set_text_color(s_steps_label_layer, GColorBlack);
  text_layer_set_font(s_steps_label_layer, fonts_get_system_font(FONT_STEPS_LABEL));
  text_layer_set_text_alignment(s_steps_label_layer, GTextAlignmentCenter);
  text_layer_set_text(s_steps_label_layer, "STEPS");
  layer_add_child(window_layer, text_layer_get_layer(s_steps_label_layer));
  
  // Initialize displays
  update_time();
  update_battery();
  update_weather();
  update_steps();
  update_heart_rate();
  
  // Apply initial layout
  reposition_layers();
}

// Main window unload
static void main_window_unload(Window *window) {
  layer_destroy(s_background_layer);
  text_layer_destroy(s_day_name_layer);
  text_layer_destroy(s_day_number_layer);
  text_layer_destroy(s_month_name_layer);
  text_layer_destroy(s_temperature_layer);
  text_layer_destroy(s_weather_condition_layer);
  text_layer_destroy(s_hour_layer);
  text_layer_destroy(s_minute_layer);
  text_layer_destroy(s_battery_text_layer);
  text_layer_destroy(s_steps_count_layer);
  text_layer_destroy(s_steps_label_layer);
  layer_destroy(s_divider_layer);
  
  bitmap_layer_destroy(s_weather_icon_layer);
  bitmap_layer_destroy(s_battery_icon_layer);
  
  if (s_weather_icon) {
    gbitmap_destroy(s_weather_icon);
  }
  if (s_battery_icon) {
    gbitmap_destroy(s_battery_icon);
  }
}

// Init
static void init() {
  // Load persisted module assignments
  if (persist_exists(PERSIST_KEY_Q1_MODULE)) {
    s_quadrant_modules[0] = (ModuleType)persist_read_int(PERSIST_KEY_Q1_MODULE);
  }
  if (persist_exists(PERSIST_KEY_Q2_MODULE)) {
    s_quadrant_modules[1] = (ModuleType)persist_read_int(PERSIST_KEY_Q2_MODULE);
  }
  if (persist_exists(PERSIST_KEY_Q3_MODULE)) {
    s_quadrant_modules[2] = (ModuleType)persist_read_int(PERSIST_KEY_Q3_MODULE);
  }
  if (persist_exists(PERSIST_KEY_Q4_MODULE)) {
    s_quadrant_modules[3] = (ModuleType)persist_read_int(PERSIST_KEY_Q4_MODULE);
  }
  
  // Load persisted background settings
  if (persist_exists(PERSIST_KEY_Q1_BACKGROUND)) {
    s_quadrant_backgrounds[0] = persist_read_bool(PERSIST_KEY_Q1_BACKGROUND);
  }
  if (persist_exists(PERSIST_KEY_Q2_BACKGROUND)) {
    s_quadrant_backgrounds[1] = persist_read_bool(PERSIST_KEY_Q2_BACKGROUND);
  }
  if (persist_exists(PERSIST_KEY_Q3_BACKGROUND)) {
    s_quadrant_backgrounds[2] = persist_read_bool(PERSIST_KEY_Q3_BACKGROUND);
  }
  if (persist_exists(PERSIST_KEY_Q4_BACKGROUND)) {
    s_quadrant_backgrounds[3] = persist_read_bool(PERSIST_KEY_Q4_BACKGROUND);
  }
  
#ifdef PBL_COLOR
  // Load persisted colors (default to light gray if not set)
  s_quadrant_colors[0] = persist_exists(PERSIST_KEY_Q1_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q1_COLOR)) : GColorLightGray;
  s_quadrant_colors[1] = persist_exists(PERSIST_KEY_Q2_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q2_COLOR)) : GColorLightGray;
  s_quadrant_colors[2] = persist_exists(PERSIST_KEY_Q3_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q3_COLOR)) : GColorLightGray;
  s_quadrant_colors[3] = persist_exists(PERSIST_KEY_Q4_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q4_COLOR)) : GColorLightGray;
  
  // Load persisted auto text color settings (default to true)
  if (persist_exists(PERSIST_KEY_Q1_AUTO_TEXT)) {
    s_auto_text_color[0] = persist_read_bool(PERSIST_KEY_Q1_AUTO_TEXT);
  }
  if (persist_exists(PERSIST_KEY_Q2_AUTO_TEXT)) {
    s_auto_text_color[1] = persist_read_bool(PERSIST_KEY_Q2_AUTO_TEXT);
  }
  if (persist_exists(PERSIST_KEY_Q3_AUTO_TEXT)) {
    s_auto_text_color[2] = persist_read_bool(PERSIST_KEY_Q3_AUTO_TEXT);
  }
  if (persist_exists(PERSIST_KEY_Q4_AUTO_TEXT)) {
    s_auto_text_color[3] = persist_read_bool(PERSIST_KEY_Q4_AUTO_TEXT);
  }
  
  // Load persisted custom text colors (default to black)
  s_custom_text_color[0] = persist_exists(PERSIST_KEY_Q1_TEXT_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q1_TEXT_COLOR)) : GColorBlack;
  s_custom_text_color[1] = persist_exists(PERSIST_KEY_Q2_TEXT_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q2_TEXT_COLOR)) : GColorBlack;
  s_custom_text_color[2] = persist_exists(PERSIST_KEY_Q3_TEXT_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q3_TEXT_COLOR)) : GColorBlack;
  s_custom_text_color[3] = persist_exists(PERSIST_KEY_Q4_TEXT_COLOR) ? 
    GColorFromHEX(persist_read_int(PERSIST_KEY_Q4_TEXT_COLOR)) : GColorBlack;
#endif
  
  // Load persisted settings from storage
  if (persist_exists(PERSIST_KEY_USE_CELSIUS)) {
    s_use_celsius = persist_read_bool(PERSIST_KEY_USE_CELSIUS);
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Loaded persisted s_use_celsius: %d", s_use_celsius);
  }
  
  if (persist_exists(PERSIST_KEY_ALT_WEATHER_LAYOUT)) {
    s_alt_weather_layout = persist_read_bool(PERSIST_KEY_ALT_WEATHER_LAYOUT);
    APP_LOG(APP_LOG_LEVEL_DEBUG, "Loaded persisted s_alt_weather_layout: %d", s_alt_weather_layout);
  }
  
  // Create main window
  s_main_window = window_create();
  window_set_window_handlers(s_main_window, (WindowHandlers) {
    .load = main_window_load,
    .unload = main_window_unload
  });
  window_stack_push(s_main_window, true);
  
  // Register services
  tick_timer_service_subscribe(MINUTE_UNIT, tick_handler);
  battery_state_service_subscribe(battery_callback);
  
  // Subscribe to health service if available
  if (health_service_events_subscribe(health_handler, NULL)) {
    // Force initial update of steps
    update_steps();
  }
  
  // Register AppMessage callbacks
  app_message_register_inbox_received(inbox_received_callback);
  app_message_register_inbox_dropped(inbox_dropped_callback);
  app_message_register_outbox_failed(outbox_failed_callback);
  app_message_register_outbox_sent(outbox_sent_callback);
  app_message_open(512, 512);
}

// Deinit
static void deinit() {
  health_service_events_unsubscribe();
  window_destroy(s_main_window);
}

// Main
int main(void) {
  init();
  app_event_loop();
  deinit();
}
