#include "ui.h"

#include <Arduino.h>
#include <cmath>
#include <lvgl.h>
#include <time.h>

#include "app_config.h"
#include "display/display_port.h"
#include "ui/hourly_view.h"
#include "ui/logo_icon.h"
#include "ui/problem_graphics.h"
#include "weather/alpine.h"
#include "weather/weather.h"

using forecast::Danger;

namespace ui {
namespace {

constexpr int32_t kHeaderH = 56;
constexpr int32_t kTabBarH = 64;
constexpr uint32_t kBgColor = 0x10161F;
constexpr uint32_t kPanelColor = 0x1C2633;
constexpr uint32_t kAccentColor = 0x4FA3E0;
constexpr uint32_t kClockColor = 0xFFC857;  // warm gold
constexpr uint32_t kMutedColor = 0x9AA8B8;
constexpr uint32_t kBodyColor = 0xD8E0E8;

lv_obj_t *s_regionLabel = nullptr;
lv_obj_t *s_issuedLabel = nullptr;
lv_obj_t *s_warnIcon = nullptr;  // header: shown when the avalanche forecast isn't current

// ---- Freshness (issue #1): inputs copied from the last forecast/weather, plus the
// Danger tab objects to restyle. Re-evaluated every minute by the clock timer.
constexpr time_t kOverdueGrace = 2 * 3600;   // daily check runs ~30 min after validUntil, plus rechecks
constexpr time_t kExpiredAfter = 24 * 3600;  // past validUntil by a day
constexpr time_t kWeatherStale = 2 * 3600;
constexpr uint32_t kWarnColor = 0xF7B731;     // amber
constexpr uint32_t kExpiredColor = 0xFF6B3D;  // red-orange

struct FreshnessState {
    bool haveForecast = false;
    String issued;
    time_t validUntil = 0;
    time_t dayDate[forecast::kDays] = {};
    lv_obj_t *dayHeader[forecast::kDays] = {};
    lv_obj_t *dayPast[forecast::kDays] = {};
    lv_obj_t *cells[forecast::kDays][3] = {};
    time_t wxFetched = 0;
    bool wxError = false;
    int lastKey = -1;  // restyle only when the computed state changes
} s_fresh;

void applyFreshness();
lv_obj_t *makeBox(lv_obj_t *parent, lv_flex_flow_t flow);
lv_obj_t *s_statusLabel = nullptr;
lv_obj_t *s_dangerTab = nullptr;
lv_obj_t *s_dangerGrid = nullptr;  // rebuilt on each forecast; the footer below it is persistent
lv_obj_t *s_refreshBtn = nullptr;
bool s_rotationPaused = false;     // play/pause button: true = tabs change only by hand
uint32_t s_rotationResumedMs = 0;  // when play was last pressed (0 = never)
void (*s_refreshCb)() = nullptr;
void (*s_wifiSetupCb)() = nullptr;
constexpr uint32_t kWifiHoldMs = 3000;
lv_obj_t *s_problemsTab = nullptr;
lv_obj_t *s_conditionsTab = nullptr;
lv_obj_t *s_detailsTab = nullptr;
void buildAlpineStrip(lv_obj_t *parent);
void updateAlpineStrip();

// ---------------------------------------------------------------- helpers

lv_obj_t *makeLabel(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color = 0xFFFFFF) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

lv_obj_t *makeWrappedLabel(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color) {
    lv_obj_t *l = makeLabel(parent, text, font, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

lv_obj_t *makePanel(lv_obj_t *parent) {
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_style_bg_color(p, lv_color_hex(kPanelColor), 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_radius(p, 10, 0);
    lv_obj_set_style_pad_all(p, 12, 0);
    lv_obj_set_size(p, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p, 6, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

/** Card with a heading and wrapped body text. Skipped if body is empty. */
void addTextCard(lv_obj_t *parent, const char *heading, const String &body) {
    if (body.isEmpty()) return;
    lv_obj_t *card = makePanel(parent);
    makeLabel(card, heading, &lv_font_montserrat_24, kAccentColor);
    makeWrappedLabel(card, body.c_str(), &lv_font_montserrat_20, kBodyColor);
}

void prepareScrollTab(lv_obj_t *tab) {
    lv_obj_clean(tab);
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(tab, 12, 0);
    lv_obj_set_style_pad_row(tab, 12, 0);
    lv_obj_scroll_to_y(tab, 0, LV_ANIM_OFF);
}

void styleDangerCell(lv_obj_t *cell, Danger d) {
    lv_obj_set_style_bg_color(cell, lv_color_hex(forecast::dangerColor(d)), 0);
    lv_obj_t *label = lv_obj_get_child(cell, 0);
    lv_label_set_text(label, forecast::dangerName(d));
    lv_obj_set_style_text_color(label, lv_color_hex(forecast::dangerTextColor(d)), 0);
}

/** Round, transparent icon button for the right side of the header. The icon is child 0. */
lv_obj_t *makeHeaderButton(lv_obj_t *header, const char *symbol, int32_t size, int32_t xOfs) {
    lv_obj_t *btn = lv_button_create(header);
    lv_obj_set_size(btn, size, size);
    lv_obj_align(btn, LV_ALIGN_RIGHT_MID, xOfs, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x2A3A4D), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_text_color(btn, lv_color_white(), 0);
    lv_obj_set_style_text_color(btn, lv_color_hex(0x55606C), LV_STATE_DISABLED);
    lv_obj_set_style_text_font(btn, &lv_font_montserrat_24, 0);
    lv_obj_t *icon = lv_label_create(btn);
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return btn;
}

// ---------------------------------------------------------------- Danger tab

void buildDangerTab(const forecast::Forecast &fc) {
    static const int32_t cols[] = {200, LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t rows[] = {50, LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};

    lv_obj_t *grid = s_dangerGrid;
    lv_obj_clean(grid);
    lv_obj_set_grid_dsc_array(grid, cols, rows);

    for (int day = 0; day < forecast::kDays; ++day) {
        lv_obj_t *hb = makeBox(grid, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(hb, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_grid_cell(hb, LV_GRID_ALIGN_CENTER, day + 1, 1, LV_GRID_ALIGN_CENTER, 0, 1);
        makeLabel(hb, fc.days[day].label.c_str(), &lv_font_montserrat_24);
        lv_obj_t *past = makeLabel(hb, "Past", &lv_font_montserrat_14, kMutedColor);
        lv_obj_add_flag(past, LV_OBJ_FLAG_HIDDEN);
        s_fresh.dayHeader[day] = hb;
        s_fresh.dayPast[day] = past;
        s_fresh.dayDate[day] = fc.days[day].date;
    }

    static const char *bands[] = {"Alpine", "Treeline", "Below Treeline"};
    for (int band = 0; band < 3; ++band) {
        lv_obj_t *bl = makeLabel(grid, bands[band], &lv_font_montserrat_24);
        lv_obj_set_grid_cell(bl, LV_GRID_ALIGN_START, 0, 1, LV_GRID_ALIGN_CENTER, band + 1, 1);

        for (int day = 0; day < forecast::kDays; ++day) {
            const auto &r = fc.days[day];
            const Danger d = band == 0 ? r.alpine : (band == 1 ? r.treeline : r.belowTreeline);
            lv_obj_t *cell = lv_obj_create(grid);
            lv_obj_set_grid_cell(cell, LV_GRID_ALIGN_STRETCH, day + 1, 1, LV_GRID_ALIGN_STRETCH, band + 1, 1);
            lv_obj_set_style_border_width(cell, 0, 0);
            lv_obj_set_style_radius(cell, 8, 0);
            lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(cell, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t *l = makeLabel(cell, "", &lv_font_montserrat_20);
            lv_obj_center(l);
            styleDangerCell(cell, d);
            s_fresh.cells[day][band] = cell;
        }
    }

    s_fresh.haveForecast = fc.valid;
    s_fresh.issued = fc.issued;
    s_fresh.validUntil = fc.validUntilUtc;
    s_fresh.lastKey = -1;
    applyFreshness();
}

/** Danger tab skeleton: grid (filled by buildDangerTab) + footer with issued time and status. */
void buildDangerSkeleton() {
    lv_obj_set_style_pad_all(s_dangerTab, 12, 0);
    lv_obj_set_style_pad_row(s_dangerTab, 8, 0);
    lv_obj_set_flex_flow(s_dangerTab, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_dangerTab, LV_OBJ_FLAG_SCROLLABLE);

    s_dangerGrid = lv_obj_create(s_dangerTab);
    lv_obj_set_width(s_dangerGrid, LV_PCT(100));
    lv_obj_set_flex_grow(s_dangerGrid, 1);
    lv_obj_set_style_bg_opa(s_dangerGrid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_dangerGrid, 0, 0);
    lv_obj_set_style_pad_all(s_dangerGrid, 0, 0);
    lv_obj_set_style_pad_gap(s_dangerGrid, 8, 0);
    lv_obj_remove_flag(s_dangerGrid, LV_OBJ_FLAG_SCROLLABLE);

    buildAlpineStrip(s_dangerTab);

    lv_obj_t *footer = lv_obj_create(s_dangerTab);
    lv_obj_set_size(footer, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(footer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(footer, 0, 0);
    lv_obj_set_style_pad_all(footer, 0, 0);
    lv_obj_remove_flag(footer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_issuedLabel = makeLabel(footer, "", &lv_font_montserrat_14, kBodyColor);
    s_statusLabel = makeLabel(footer, "", &lv_font_montserrat_14, kMutedColor);
}

// ---------------------------------------------------------------- Mountain conditions strip
//
// Under the danger grid: modelled snowfall totals, freezing level and ridge wind (Open-Meteo).
// Hidden until the first data arrives. Totals are relative to now, so they're
// recomputed on new data and at the top of each hour.

weather::Alpine s_alpine;

constexpr int kAlpineTiles = 6;
struct AlpineStrip {
    lv_obj_t *panel = nullptr;
    lv_obj_t *value[kAlpineTiles] = {};
    lv_obj_t *windCaption = nullptr;  // carries the wind unit
} s_alp;

// A 6 x 2 grid of plain labels (captions over values): few objects, since internal RAM
// is shared with TLS.
void buildAlpineStrip(lv_obj_t *parent) {
    static const char *const kCaptions[kAlpineTiles] = {"Snow 24 h", "Snow 48 h", "Snow 72 h",
                                                        "Next 48 h", "Freezing level", "Ridge wind"};
    static const int32_t cols[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                   LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t rows[] = {LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
    s_alp.panel = makePanel(parent);
    lv_obj_set_layout(s_alp.panel, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(s_alp.panel, cols, rows);
    lv_obj_set_style_pad_ver(s_alp.panel, 6, 0);
    lv_obj_set_style_pad_row(s_alp.panel, 0, 0);
    lv_obj_add_flag(s_alp.panel, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < kAlpineTiles; ++i) {
        lv_obj_t *caption = makeLabel(s_alp.panel, kCaptions[i], &lv_font_montserrat_14, kMutedColor);
        lv_obj_set_grid_cell(caption, LV_GRID_ALIGN_CENTER, i, 1, LV_GRID_ALIGN_CENTER, 0, 1);
        if (i == kAlpineTiles - 1) s_alp.windCaption = caption;
        s_alp.value[i] = makeLabel(s_alp.panel, "", &lv_font_montserrat_24);
        lv_obj_set_grid_cell(s_alp.value[i], LV_GRID_ALIGN_CENTER, i, 1, LV_GRID_ALIGN_CENTER, 1, 1);
    }
}

void setTile(int i, const String &value, const char *unit, uint32_t color = 0xFFFFFF) {
    String text = value;
    if (unit[0]) text += String(" ") + unit;
    lv_label_set_text(s_alp.value[i], text.c_str());
    lv_obj_set_style_text_color(s_alp.value[i], lv_color_hex(color), 0);
}

String fmtSnow(float cm, bool metric) {
    char buf[12];
    if (!metric) snprintf(buf, sizeof buf, "%.1f", cm / 2.54f);
    else snprintf(buf, sizeof buf, cm > 0 && cm < 1 ? "%.1f" : "%.0f", cm);  // a trace shows as 0.3, not 0
    return buf;
}

void updateAlpineStrip() {
    if (s_alp.panel == nullptr || !s_alpine.valid) return;
    const auto &a = s_alpine;
    const bool m = a.metric;
    // Before NTP sync (e.g. offline after a power loss) use the download time instead.
    const time_t now = time(nullptr) > 1700000000 ? time(nullptr) : a.fetched;
    const char *snowUnit = m ? "cm" : "in";
    lv_label_set_text(s_alp.windCaption, m ? "Ridge wind km/h" : "Ridge wind mph");
    setTile(0, fmtSnow(a.snowfall(now - 24 * 3600, now), m), snowUnit);
    setTile(1, fmtSnow(a.snowfall(now - 48 * 3600, now), m), snowUnit);
    setTile(2, fmtSnow(a.snowfall(now - 72 * 3600, now), m), snowUnit);
    setTile(3, "+" + fmtSnow(a.snowfall(now, now + 48 * 3600), m), snowUnit, kAccentColor);

    const weather::AlpineHour *h = a.at(now);
    if (h == nullptr) {
        setTile(4, "-", "");
        setTile(5, "-", "");
    } else {
        setTile(4, fmtFreezingLevel(h->freezingLevel, a.groundElevation, m), m ? "m" : "ft");
        if (isnan(h->windSpeed)) {
            setTile(5, "-", "");
        } else {
            const float speed = m ? h->windSpeed : h->windSpeed / 1.609f;
            setTile(5, String(weather::windDirName(h->windDeg)) + " " + String(lroundf(speed)), "",
                    windClassColor(h->windSpeed));
        }
    }
    lv_obj_remove_flag(s_alp.panel, LV_OBJ_FLAG_HIDDEN);
}

// ---------------------------------------------------------------- Problems tab

lv_obj_t *makeBox(lv_obj_t *parent, lv_flex_flow_t flow);

void buildProblemsTab(const forecast::Forecast &fc) {
    prepareScrollTab(s_problemsTab);

    if (fc.problems.empty()) {
        makeLabel(s_problemsTab, fc.valid ? "No avalanche problems listed." : "", &lv_font_montserrat_24);
        return;
    }

    static const char *const kLikelihoodLabels[5] = {"Unlikely", "", "", "", "Almost certain"};
    static const char *const kSizeLabels[5] = {"1 Small", "2", "3", "4", "5 Very large"};
    constexpr int32_t kRoseSize = 170;
    constexpr int32_t kScaleWidth = 340;

    for (const auto &p : fc.problems) {
        lv_obj_t *card = makePanel(s_problemsTab);
        lv_obj_set_style_pad_row(card, 10, 0);
        makeLabel(card, p.type.c_str(), &lv_font_montserrat_28, kAccentColor);

        // Aspect/elevation rose (left), facts and likelihood/size scales (right)
        lv_obj_t *body = makeBox(card, LV_FLEX_FLOW_ROW);
        lv_obj_set_width(body, LV_PCT(100));
        lv_obj_set_style_pad_column(body, 28, 0);

        lv_obj_t *roseCol = makeBox(body, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(roseCol, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(roseCol, 4, 0);
        createAspectRose(roseCol, p.aspectMask, kRoseSize);
        makeLabel(roseCol, "Centre: Alpine\nOuter: Below treeline", &lv_font_montserrat_14, kMutedColor);

        lv_obj_t *info = makeBox(body, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_grow(info, 1);
        lv_obj_set_style_pad_row(info, 6, 0);
        makeLabel(info, ("Elevation: " + p.elevations + "\nAspects: " + p.aspects).c_str(), &lv_font_montserrat_20);
        lv_obj_t *likely = makeLabel(info, ("Likelihood: " + p.likelihood).c_str(), &lv_font_montserrat_20);
        lv_obj_set_style_pad_top(likely, 8, 0);
        createRangeScale(info, p.likelihoodMin, p.likelihoodMax, kScaleWidth, kLikelihoodLabels);
        lv_obj_t *size = makeLabel(info, ("Expected size: " + p.size).c_str(), &lv_font_montserrat_20);
        lv_obj_set_style_pad_top(size, 8, 0);
        createRangeScale(info, p.sizeMin, p.sizeMax, kScaleWidth, kSizeLabels);

        makeWrappedLabel(card, p.comment.c_str(), &lv_font_montserrat_20, kBodyColor);
    }
}

// ---------------------------------------------------------------- Conditions tab

void buildConditionsTab(const forecast::Forecast &fc) {
    prepareScrollTab(s_conditionsTab);
    addTextCard(s_conditionsTab, "Avalanche Summary", fc.avalancheSummary);
    addTextCard(s_conditionsTab, "Snowpack Summary", fc.snowpackSummary);
    addTextCard(s_conditionsTab, "Weather Summary", fc.weatherSummary);
}

// ---------------------------------------------------------------- Details tab

void buildDetailsTab(const forecast::Forecast &fc) {
    prepareScrollTab(s_detailsTab);
    addTextCard(s_detailsTab, "Highlights", fc.highlights);

    String advice;
    for (const auto &a : fc.travelAdvice) {
        if (advice.length()) advice += "\n";
        advice += "\xE2\x80\xA2 " + a;
    }
    addTextCard(s_detailsTab, "Terrain and Travel Advice", advice);
    addTextCard(s_detailsTab, "Confidence", fc.confidence);
    addTextCard(s_detailsTab, "Region", fc.title);
}

// ---------------------------------------------------------------- Weather tab
//
// Left card: current conditions. Right card: daily forecast rows.
// Built once; showWeather() updates labels/images and rebuilds the day rows.

constexpr uint32_t kLowTempColor = 0x7FD1F5;

struct WeatherUi {
    lv_obj_t *message;  // shown until the first successful download
    lv_obj_t *content;
    lv_obj_t *icon;
    lv_obj_t *temp;
    lv_obj_t *desc;
    lv_obj_t *feels;
    lv_obj_t *updated;
    lv_obj_t *windIcon;
    lv_obj_t *wind;
    lv_obj_t *gust;
    lv_obj_t *stats;
    lv_obj_t *moonIcon;
    lv_obj_t *moon;
    lv_obj_t *sun;
    lv_obj_t *days;
    bool valid;
} s_wx;

lv_obj_t *makeBox(lv_obj_t *parent, lv_flex_flow_t flow) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    return o;
}

String fmtTemp(float t, bool unit, bool metric) {
    long v = lroundf(t);
    String s = String(v) + "\xC2\xB0";
    if (unit) s += metric ? "C" : "F";
    return s;
}

String fmtClock(time_t t) {
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[8];
    strftime(buf, sizeof buf, "%H:%M", &tm);
    return buf;
}

String fmtPrecip(float v, bool metric) {
    char buf[16];
    if (metric) snprintf(buf, sizeof buf, v < 10 ? "%.1f mm" : "%.0f mm", v);
    else snprintf(buf, sizeof buf, "%.2f in", v);
    return buf;
}

void buildWeatherTab(lv_obj_t *tab) {
    lv_obj_set_style_pad_all(tab, 12, 0);
    lv_obj_remove_flag(tab, LV_OBJ_FLAG_SCROLLABLE);

    s_wx.message = makeWrappedLabel(tab, "Waiting for weather...", &lv_font_montserrat_24, kMutedColor);
    lv_obj_set_width(s_wx.message, LV_PCT(80));
    lv_obj_set_style_text_align(s_wx.message, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_wx.message);

    s_wx.content = makeBox(tab, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(s_wx.content, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_column(s_wx.content, 12, 0);
    lv_obj_add_flag(s_wx.content, LV_OBJ_FLAG_HIDDEN);

    // ---- current conditions card
    lv_obj_t *now = makePanel(s_wx.content);
    lv_obj_set_size(now, 340, LV_PCT(100));
    lv_obj_set_style_pad_row(now, 10, 0);

    lv_obj_t *top = makeBox(now, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(top, 10, 0);
    s_wx.icon = lv_image_create(top);
    lv_obj_t *col = makeBox(top, LV_FLEX_FLOW_COLUMN);
    s_wx.temp = makeLabel(col, "", &lv_font_montserrat_40);
    s_wx.desc = makeLabel(col, "", &lv_font_montserrat_20, kAccentColor);
    s_wx.feels = makeLabel(col, "", &lv_font_montserrat_14, kBodyColor);
    s_wx.updated = makeLabel(col, "", &lv_font_montserrat_14, kMutedColor);

    lv_obj_t *windRow = makeBox(now, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(windRow, 10, 0);
    lv_obj_set_flex_align(windRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_wx.windIcon = lv_image_create(windRow);
    lv_obj_t *windCol = makeBox(windRow, LV_FLEX_FLOW_COLUMN);
    s_wx.wind = makeLabel(windCol, "", &lv_font_montserrat_20);
    s_wx.gust = makeLabel(windCol, "", &lv_font_montserrat_14, kBodyColor);

    s_wx.stats = makeLabel(now, "", &lv_font_montserrat_14, kBodyColor);
    lv_obj_set_style_text_line_space(s_wx.stats, 4, 0);

    lv_obj_t *skyRow = makeBox(now, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(skyRow, 10, 0);
    lv_obj_set_flex_align(skyRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_wx.moonIcon = lv_image_create(skyRow);
    s_wx.moon = makeLabel(skyRow, "", &lv_font_montserrat_14, kBodyColor);
    s_wx.sun = makeLabel(skyRow, "", &lv_font_montserrat_14, kBodyColor);
    lv_obj_set_style_pad_left(s_wx.sun, 8, 0);

    // ---- daily forecast card
    s_wx.days = makePanel(s_wx.content);
    lv_obj_set_height(s_wx.days, LV_PCT(100));
    lv_obj_set_flex_grow(s_wx.days, 1);
    lv_obj_set_style_pad_row(s_wx.days, 4, 0);
    lv_obj_set_style_pad_ver(s_wx.days, 6, 0);
}

void addDayRow(const weather::Day &d, bool metric) {
    lv_obj_t *row = makeBox(s_wx.days, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_grow(row, 1);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);

    lv_obj_t *label = makeLabel(row, d.label.c_str(), &lv_font_montserrat_20);
    lv_obj_set_width(label, 66);
    lv_obj_t *icon = lv_image_create(row);
    lv_image_set_src(icon, weather::smallIcon(d.conditionId));
    lv_obj_t *hi = makeLabel(row, fmtTemp(d.tempMax, false, metric).c_str(), &lv_font_montserrat_20);
    lv_obj_set_width(hi, 48);
    lv_obj_set_style_text_align(hi, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *lo = makeLabel(row, fmtTemp(d.tempMin, false, metric).c_str(), &lv_font_montserrat_20, kLowTempColor);
    lv_obj_set_width(lo, 48);
    lv_obj_set_style_text_align(lo, LV_TEXT_ALIGN_RIGHT, 0);

    String detail = d.description;
    String precip;
    if (d.snow >= 0.1f) precip += "Snow " + fmtPrecip(d.snow, metric);
    if (d.rain >= 0.1f) precip += (precip.length() ? "  Rain " : "Rain ") + fmtPrecip(d.rain, metric);
    if (d.pop > 0) precip += (precip.length() ? "  (" : "(") + String(d.pop) + "%)";
    if (precip.length()) detail += "\n" + precip;
    lv_obj_t *det = makeLabel(row, detail.c_str(), &lv_font_montserrat_14, kBodyColor);
    lv_obj_set_flex_grow(det, 1);
    lv_obj_set_style_pad_left(det, 8, 0);
    lv_label_set_long_mode(det, LV_LABEL_LONG_DOT);
}

// ---------------------------------------------------------------- Freshness

int localDayNumber(time_t t) {
    struct tm tm;
    localtime_r(&t, &tm);
    return (tm.tm_year + 1900) * 1000 + tm.tm_yday;
}

enum class Freshness { Fresh, Overdue, Expired, Unknown };

void applyFreshness() {
    if (s_issuedLabel == nullptr || s_warnIcon == nullptr) return;
#ifdef FRESHNESS_TEST_OFFSET_HOURS
    // Test hook: pretend it's later, e.g. -DFRESHNESS_TEST_OFFSET_HOURS=46 (see AGENTS.md).
    const time_t now = time(nullptr) + FRESHNESS_TEST_OFFSET_HOURS * 3600L;
#else
    const time_t now = time(nullptr);
#endif
    const bool clockOk = now > 1700000000;

    Freshness state = Freshness::Fresh;
    if (s_fresh.haveForecast) {
        if (!clockOk) state = Freshness::Unknown;
        else if (s_fresh.validUntil && now > s_fresh.validUntil + kExpiredAfter) state = Freshness::Expired;
        else if (s_fresh.validUntil && now > s_fresh.validUntil + kOverdueGrace) state = Freshness::Overdue;
    }
    uint8_t past = 0;
    if (s_fresh.haveForecast && clockOk) {
        for (int d = 0; d < forecast::kDays; ++d) {
            if (s_fresh.dayDate[d] && localDayNumber(s_fresh.dayDate[d]) < localDayNumber(now)) past |= 1 << d;
        }
    }
    const bool wxStale = clockOk && s_wx.valid && s_fresh.wxFetched && !s_fresh.wxError &&
                         now - s_fresh.wxFetched > kWeatherStale;

    const int key = (int)state | (past << 4) | (wxStale << 8);
    if (key == s_fresh.lastKey) return;
    s_fresh.lastKey = key;

    // Header: warning icon + location colour.
    const uint32_t warn = state == Freshness::Expired ? kExpiredColor : kWarnColor;
    if (state == Freshness::Fresh) {
        lv_obj_add_flag(s_warnIcon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(s_regionLabel, lv_color_hex(kAccentColor), 0);
    } else {
        lv_obj_remove_flag(s_warnIcon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(s_warnIcon, lv_color_hex(warn), 0);
        lv_obj_set_style_text_color(s_regionLabel, lv_color_hex(warn), 0);
        lv_obj_align_to(s_warnIcon, s_regionLabel, LV_ALIGN_OUT_LEFT_MID, -8, 0);
    }

    // Danger footer: plain words.
    String text;
    uint32_t color = kBodyColor;
    if (!s_fresh.haveForecast) {
        text = s_fresh.issued;  // placeholder, e.g. "Waiting for forecast..."
    } else {
        switch (state) {
            case Freshness::Fresh: text = "Issued " + s_fresh.issued; break;
            case Freshness::Overdue: text = "Not yet updated - issued " + s_fresh.issued; color = warn; break;
            case Freshness::Expired: text = "Expired - issued " + s_fresh.issued; color = warn; break;
            case Freshness::Unknown:
                text = "Issued " + s_fresh.issued + " - can't confirm it's current (clock not set)";
                color = warn;
                break;
        }
    }
    lv_label_set_text(s_issuedLabel, text.c_str());
    lv_obj_set_style_text_color(s_issuedLabel, lv_color_hex(color), 0);

    // Danger grid: fade past days; outline the remaining days once expired.
    for (int d = 0; d < forecast::kDays; ++d) {
        const bool isPast = past & (1 << d);
        if (s_fresh.dayHeader[d] == nullptr) continue;
        lv_obj_set_style_opa(s_fresh.dayHeader[d], isPast ? LV_OPA_40 : LV_OPA_COVER, 0);
        if (isPast) lv_obj_remove_flag(s_fresh.dayPast[d], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_fresh.dayPast[d], LV_OBJ_FLAG_HIDDEN);
        for (int b = 0; b < 3; ++b) {
            lv_obj_t *cell = s_fresh.cells[d][b];
            if (cell == nullptr) continue;
            lv_obj_set_style_opa(cell, isPast ? LV_OPA_40 : LV_OPA_COVER, 0);
            const bool outline = state == Freshness::Expired && !isPast;
            lv_obj_set_style_border_width(cell, outline ? 3 : 0, 0);
            lv_obj_set_style_border_color(cell, lv_color_hex(kExpiredColor), 0);
        }
    }

    // Weather: "Updated" line turns amber when the data is more than 2 h old.
    if (s_wx.valid && !s_fresh.wxError) {
        lv_obj_set_style_text_color(s_wx.updated, lv_color_hex(wxStale ? kWarnColor : kMutedColor), 0);
    }
}

/**
 * Cycles Weather -> Hourly -> Danger -> Problems every TAB_ROTATE_SECONDS, so a wall display
 * shows everything without being touched. Any touch pauses it for TAB_ROTATE_PAUSE_SECONDS
 * after the last touch; the header's pause button stops it until play is pressed.
 * Runs as an lv_timer, so it's in the LVGL task (no lock needed).
 */
void startTabRotation(lv_obj_t *tv) {
    if (TAB_ROTATE_SECONDS <= 0) return;  // disabled
    lv_timer_create(
        [](lv_timer_t *t) {
            constexpr uint32_t kRotateMs = TAB_ROTATE_SECONDS * 1000UL;
            constexpr uint32_t kPauseMs = TAB_ROTATE_PAUSE_SECONDS * 1000UL;
            constexpr uint32_t kRotatingTabs = 4;  // Weather, Hourly, Danger, Problems (tab order in build())
            static uint32_t lastSwitch = millis();
            static uint32_t resumeSeen = 0;

            if (s_rotationPaused) return;
            const uint32_t now = millis();
            // Play was pressed: the current tab gets a full turn, then rotation continues.
            if (resumeSeen != s_rotationResumedMs) lastSwitch = resumeSeen = s_rotationResumedMs;
            // Don't redraw a dark screen or under a dialog / the firmware-update overlay.
            if (!display::screenOn() || lv_obj_get_child_count(lv_layer_top()) > 0) return;
            const uint32_t touched = display::lastTouchMs();  // updated on every touch poll
            // The tap on play is itself a touch, but it must not start the touch pause.
            const bool tapOnPlay = resumeSeen != 0 && static_cast<int32_t>(touched - resumeSeen) <= 0;
            if (touched != 0 && !tapOnPlay && now - touched < kPauseMs) return;
            // The first switch after a pause comes as soon as the pause ends.
            const bool afterPause = touched != 0 && static_cast<int32_t>(touched - lastSwitch) > 0;
            if (!afterPause && now - lastSwitch < kRotateMs) return;

            lv_obj_t *view = static_cast<lv_obj_t *>(lv_timer_get_user_data(t));
            const uint32_t current = lv_tabview_get_tab_active(view);
            // From a tab outside the rotation (Conditions, Details), start again at Weather.
            const uint32_t next = current + 1 < kRotatingTabs ? current + 1 : 0;
            lv_tabview_set_active(view, next, LV_ANIM_OFF);  // no slide: each frame is a full redraw
            lastSwitch = now;
        },
        1000, tv);
}

/** Modal "Change Wi-Fi?" dialog, opened by holding the refresh button. */
void confirmWifiSetup() {
    if (s_wifiSetupCb == nullptr) return;
    lv_obj_t *box = lv_msgbox_create(nullptr);  // nullptr = modal, on the top layer
    lv_obj_set_width(box, 520);
    lv_obj_set_style_bg_color(box, lv_color_hex(kPanelColor), 0);
    lv_obj_set_style_text_color(box, lv_color_white(), 0);
    lv_obj_set_style_text_font(box, &lv_font_montserrat_20, 0);
    lv_msgbox_add_title(box, LV_SYMBOL_WIFI "  Change Wi-Fi?");
    lv_obj_set_style_text_font(lv_msgbox_get_title(box), &lv_font_montserrat_24, 0);
    lv_msgbox_add_text(box,
                       "The display restarts in Wi-Fi setup mode and stops updating until you finish "
                       "on your phone. Press Cancel on the setup screen to keep the current network.");
    lv_obj_t *cancel = lv_msgbox_add_footer_button(box, "Cancel");
    lv_obj_t *ok = lv_msgbox_add_footer_button(box, "Change Wi-Fi");
    for (lv_obj_t *b : {cancel, ok}) {
        lv_obj_set_height(b, 48);
        lv_obj_set_style_shadow_width(b, 0, 0);
    }
    lv_obj_set_width(ok, 180);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(0x2A3A4D), 0);
    lv_obj_set_style_bg_color(ok, lv_color_hex(kAccentColor), 0);
    lv_obj_add_event_cb(
        cancel, [](lv_event_t *e) { lv_msgbox_close(static_cast<lv_obj_t *>(lv_event_get_user_data(e))); },
        LV_EVENT_CLICKED, box);
    lv_obj_add_event_cb(
        ok, [](lv_event_t *) { s_wifiSetupCb(); }, LV_EVENT_CLICKED, nullptr);
}

// ---- Firmware update overlay (OTA): covers the whole screen on the top layer and
// swallows touches while it's up.
struct OtaOverlay {
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *bar = nullptr;
    lv_obj_t *detail = nullptr;
    lv_timer_t *closeTimer = nullptr;  // pending close after a failure
} s_ota;

void ensureOtaOverlay() {
    if (s_ota.root != nullptr) return;
    lv_obj_t *root = lv_obj_create(lv_layer_top());
    lv_obj_set_size(root, display::kWidth, display::kHeight);
    lv_obj_set_style_bg_color(root, lv_color_hex(kBgColor), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_radius(root, 0, 0);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(root, 24, 0);

    s_ota.root = root;
    s_ota.title = makeLabel(root, "", &lv_font_montserrat_40, kClockColor);
    s_ota.bar = lv_bar_create(root);
    lv_obj_set_size(s_ota.bar, 520, 28);
    lv_bar_set_range(s_ota.bar, 0, 100);
    lv_obj_set_style_bg_color(s_ota.bar, lv_color_hex(kPanelColor), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ota.bar, lv_color_hex(kAccentColor), LV_PART_INDICATOR);
    s_ota.detail = makeLabel(root, "", &lv_font_montserrat_24, kBodyColor);
    lv_obj_set_style_text_align(s_ota.detail, LV_TEXT_ALIGN_CENTER, 0);
}

}  // namespace

// ---------------------------------------------------------------- public

void showFirmwareUpdate(int percent) {
    ensureOtaOverlay();
    if (s_ota.closeTimer != nullptr) {  // a new attempt right after a failed one
        lv_timer_delete(s_ota.closeTimer);
        s_ota.closeTimer = nullptr;
    }
    lv_label_set_text(s_ota.title, LV_SYMBOL_DOWNLOAD "  Updating firmware");
    lv_obj_set_style_text_color(s_ota.title, lv_color_hex(kClockColor), 0);
    lv_obj_remove_flag(s_ota.bar, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(s_ota.bar, percent, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_ota.detail, "%d%%\nDon't unplug the display", percent);
}

void endFirmwareUpdate(const char *error) {
    ensureOtaOverlay();
    if (error == nullptr) {
        lv_label_set_text(s_ota.title, LV_SYMBOL_OK "  Update complete");
        lv_bar_set_value(s_ota.bar, 100, LV_ANIM_OFF);
        lv_label_set_text(s_ota.detail, "Restarting...");
        return;
    }
    lv_label_set_text(s_ota.title, LV_SYMBOL_WARNING "  Update failed");
    lv_obj_set_style_text_color(s_ota.title, lv_color_hex(0xF7941E), 0);
    lv_obj_add_flag(s_ota.bar, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(s_ota.detail, "%s\nThe current firmware keeps running.", error);
    // Back to the normal screens after a few seconds.
    if (s_ota.closeTimer != nullptr) lv_timer_delete(s_ota.closeTimer);
    s_ota.closeTimer = lv_timer_create(
        [](lv_timer_t *) {
            lv_obj_delete(s_ota.root);
            s_ota = {};  // the one-shot timer deletes itself
        },
        6000, nullptr);
    lv_timer_set_repeat_count(s_ota.closeTimer, 1);
}

void build(const forecast::Forecast &fc) {
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(kBgColor), 0);
    lv_obj_set_style_text_color(scr, lv_color_white(), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Header
    lv_obj_t *header = lv_obj_create(scr);
    lv_obj_set_size(header, display::kWidth, kHeaderH);
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(header, lv_color_hex(kPanelColor), 0);
    lv_obj_set_style_border_width(header, 0, 0);
    lv_obj_set_style_radius(header, 0, 0);
    lv_obj_set_style_pad_hor(header, 16, 0);
    lv_obj_set_style_pad_ver(header, 4, 0);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    // Logo + title
    lv_obj_t *brand = makeBox(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(brand, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(brand, 12, 0);
    lv_obj_align(brand, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *logo = lv_image_create(brand);
    lv_image_set_src(logo, &logo_icon);  // A8 image: drawn in the recolor colour
    lv_obj_set_style_image_recolor(logo, lv_color_white(), 0);
    lv_obj_set_style_image_recolor_opa(logo, LV_OPA_COVER, 0);
    makeLabel(brand, "Backcountry", &lv_font_montserrat_28);

    // Clock (centre). Updated by an LVGL timer, so it runs in the LVGL task (no lock needed).
    // The text only changes once a minute: every change redraws the full frame.
    lv_obj_t *clock = makeLabel(header, "--:--", &lv_font_montserrat_40, kClockColor);
    lv_obj_align(clock, LV_ALIGN_CENTER, 0, 0);
    lv_timer_create(
        [](lv_timer_t *t) {
            static int lastMinute = -1;
            const time_t now = time(nullptr);
            if (now < 1700000000) return;  // clock not set yet: keep "--:--"
            struct tm tm;
            localtime_r(&now, &tm);
            const int minute = tm.tm_hour * 60 + tm.tm_min;
            if (minute == lastMinute) return;
            lastMinute = minute;
            lv_label_set_text_fmt(static_cast<lv_obj_t *>(lv_timer_get_user_data(t)), "%02d:%02d", tm.tm_hour,
                                  tm.tm_min);
            applyFreshness();  // staleness changes with time, not just with new data
            if (tm.tm_min == 0) updateAlpineStrip();  // totals are relative to now
        },
        1000, clock);

    // Right side: location, refresh, play/pause (only when tab rotation is enabled).
    constexpr int32_t kButtonSize = 48;
    constexpr int32_t kRotateBtnW = TAB_ROTATE_SECONDS > 0 ? kButtonSize : 0;
    s_refreshBtn = makeHeaderButton(header, LV_SYMBOL_REFRESH, kButtonSize, 8 - kRotateBtnW);
    // Tap = refresh. Hold for kWifiHoldMs = "Change Wi-Fi?" (SHORT_CLICKED isn't sent after a long press).
    lv_obj_add_event_cb(
        s_refreshBtn,
        [](lv_event_t *) {
            if (s_refreshCb != nullptr) s_refreshCb();
        },
        LV_EVENT_SHORT_CLICKED, nullptr);
    lv_obj_add_event_cb(
        s_refreshBtn,
        [](lv_event_t *e) {
            static uint32_t pressedAt = 0;
            static bool fired = false;
            const lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_PRESSED) {
                pressedAt = lv_tick_get();
                fired = false;
            } else if (code == LV_EVENT_PRESSING && !fired && lv_tick_elaps(pressedAt) >= kWifiHoldMs) {
                fired = true;
                confirmWifiSetup();
            }
        },
        LV_EVENT_ALL, nullptr);

    if (TAB_ROTATE_SECONDS > 0) {
        // Shows the action a tap performs: pause while rotating, play while paused.
        lv_obj_t *rotateBtn = makeHeaderButton(header, LV_SYMBOL_PAUSE, kButtonSize, 8);
        lv_obj_add_event_cb(
            rotateBtn,
            [](lv_event_t *e) {
                s_rotationPaused = !s_rotationPaused;
                if (!s_rotationPaused) s_rotationResumedMs = millis();
                lv_obj_t *btn = static_cast<lv_obj_t *>(lv_event_get_current_target(e));
                lv_label_set_text(lv_obj_get_child(btn, 0), s_rotationPaused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE);
            },
            LV_EVENT_CLICKED, nullptr);
    }

    s_regionLabel = makeLabel(header, "", &lv_font_montserrat_24, kAccentColor);
    lv_obj_align(s_regionLabel, LV_ALIGN_RIGHT_MID, -(kButtonSize + kRotateBtnW + 4), 0);
    s_warnIcon = makeLabel(header, LV_SYMBOL_WARNING, &lv_font_montserrat_24, kWarnColor);
    lv_obj_add_flag(s_warnIcon, LV_OBJ_FLAG_HIDDEN);

    // Tabs
    lv_obj_t *tv = lv_tabview_create(scr);
    lv_obj_set_size(tv, display::kWidth, display::kHeight - kHeaderH);
    lv_obj_align(tv, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(tv, lv_color_hex(kBgColor), 0);
    lv_tabview_set_tab_bar_position(tv, LV_DIR_BOTTOM);
    lv_tabview_set_tab_bar_size(tv, kTabBarH);

    lv_obj_t *bar = lv_tabview_get_tab_bar(tv);
    lv_obj_set_style_bg_color(bar, lv_color_hex(kPanelColor), 0);
    lv_obj_set_style_text_font(bar, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(bar, lv_color_hex(kMutedColor), 0);

    lv_obj_t *weatherTab = lv_tabview_add_tab(tv, "Weather");  // first = shown at boot
    lv_obj_t *hourlyTab = lv_tabview_add_tab(tv, "Hourly");
    s_dangerTab = lv_tabview_add_tab(tv, "Danger");
    s_problemsTab = lv_tabview_add_tab(tv, "Problems");
    s_conditionsTab = lv_tabview_add_tab(tv, "Conditions");
    s_detailsTab = lv_tabview_add_tab(tv, "Details");

    const uint32_t n = lv_obj_get_child_count(bar);
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t *btn = lv_obj_get_child(bar, i);
        lv_obj_set_style_text_color(btn, lv_color_white(), LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x2A3A4D), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(btn, lv_color_hex(kAccentColor), LV_STATE_CHECKED);
    }

    buildWeatherTab(weatherTab);
    buildHourlyTab(hourlyTab);
    buildDangerSkeleton();
    showForecast(fc);
    startTabRotation(tv);
}

void showForecast(const forecast::Forecast &fc) {
    lv_label_set_text(s_regionLabel, fc.region.c_str());
    buildDangerTab(fc);  // also updates the issued line and freshness styling
    buildProblemsTab(fc);
    buildConditionsTab(fc);
    buildDetailsTab(fc);
}

void setRefreshCallback(void (*cb)()) { s_refreshCb = cb; }
void setWifiSetupCallback(void (*cb)()) { s_wifiSetupCb = cb; }

void setRefreshing(bool busy) {
    if (s_refreshBtn == nullptr) return;
    if (busy) lv_obj_add_state(s_refreshBtn, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_refreshBtn, LV_STATE_DISABLED);
}

void setStatus(const char *text, StatusLevel level) {
    if (s_statusLabel == nullptr) return;
    uint32_t color = kMutedColor;
    if (level == StatusLevel::Ok) color = 0x7CC47F;
    if (level == StatusLevel::Error) color = 0xF7941E;
    lv_obj_set_style_text_color(s_statusLabel, lv_color_hex(color), 0);
    lv_label_set_text(s_statusLabel, text);
}

void showWeather(const weather::Weather &w) {
    const auto &c = w.now;
    // Before NTP sync (e.g. offline after a power loss) use the download time instead.
    const time_t now = time(nullptr) > 1700000000 ? time(nullptr) : w.fetched;
    const bool night = c.sunrise && c.sunset && (now < c.sunrise || now > c.sunset);
    const bool m = w.metric;
    const char *speed = m ? "km/h" : "mph";

    lv_image_set_src(s_wx.icon, weather::largeIcon(c.conditionId, night));
    lv_label_set_text(s_wx.temp, fmtTemp(c.temp, true, m).c_str());
    lv_label_set_text(s_wx.desc, c.description.c_str());
    lv_label_set_text(s_wx.feels, ("Feels like " + fmtTemp(c.feelsLike, false, m)).c_str());
    if (w.fromCache) {
        struct tm tm;
        localtime_r(&w.fetched, &tm);
        char buf[32];
        strftime(buf, sizeof buf, "Saved %a %H:%M", &tm);
        lv_label_set_text(s_wx.updated, buf);
    } else {
        lv_label_set_text(s_wx.updated, ("Updated " + fmtClock(w.fetched)).c_str());
    }
    lv_obj_set_style_text_color(s_wx.updated, lv_color_hex(kMutedColor), 0);

    lv_image_set_src(s_wx.windIcon, weather::windIcon(c.windDeg));
    lv_label_set_text_fmt(s_wx.wind, "%ld %s %s", lroundf(c.windSpeed), speed, weather::windDirName(c.windDeg));
    if (c.windGust > c.windSpeed) lv_label_set_text_fmt(s_wx.gust, "Gusts %ld %s", lroundf(c.windGust), speed);
    else lv_label_set_text(s_wx.gust, "");

    lv_label_set_text_fmt(s_wx.stats, "Humidity %d%%    Clouds %d%%\nPressure %d hPa    Visibility %.0f %s",
                          c.humidity, c.clouds, c.pressure, c.visibility, m ? "km" : "mi");

    lv_image_set_src(s_wx.moonIcon, weather::moonIcon(now));
    lv_label_set_text_fmt(s_wx.moon, "%s\n%d%% lit", weather::moonPhaseName(now), weather::moonIllumination(now));
    lv_label_set_text(s_wx.sun, ("Sunrise " + fmtClock(c.sunrise) + "\nSunset  " + fmtClock(c.sunset)).c_str());

    showHourly(w);

    lv_obj_clean(s_wx.days);
    for (const auto &d : w.days) addDayRow(d, m);

    s_wx.valid = true;
    lv_obj_add_flag(s_wx.message, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_wx.content, LV_OBJ_FLAG_HIDDEN);

    s_fresh.wxFetched = w.fetched;
    s_fresh.wxError = false;
    s_fresh.lastKey = -1;
    applyFreshness();
}

void showAlpine(const weather::Alpine &a) {
    s_alpine = a;
    updateAlpineStrip();
    setHourlyAlpine(&s_alpine);
}

void setWeatherError(const char *text) {
    setHourlyMessage(text);  // only shown while the Hourly tab has no data
    if (s_wx.valid) {
        // Keep showing the last good data; flag the problem in the "Updated" line.
        s_fresh.wxError = true;
        lv_label_set_text(s_wx.updated, text);
        lv_obj_set_style_text_color(s_wx.updated, lv_color_hex(0xF7941E), 0);
    } else {
        lv_label_set_text(s_wx.message, text);
    }
}

}  // namespace ui
