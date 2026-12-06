// Material Design Icons compiled into the Button+ firmware, by name.
//
// Home Assistant sets a slot's icon as an MDI name ("mdi:fan" or "fan"); the display
// lambdas look the glyph up here and draw it with f_icon / f_icon_small (base.yaml).
// Only these icons exist on the device: an unknown name draws nothing.
//
// To add one: look its codepoint up on https://pictogrammers.com/library/mdi/, add a row
// here (keep the list sorted) AND the same "\U000Fxxxx" to the glyphs of both icon fonts
// in base.yaml. Codepoints are from @mdi 7.4.47, the font version base.yaml loads.
#pragma once
#include <cstring>
#include <string>

namespace buttonplus {

struct Icon {
  const char *name;
  const char *glyph;  // UTF-8
};

static const Icon ICONS[] = {
    {"account", "\U000F0004"},
    {"air-conditioner", "\U000F001B"},
    {"air-humidifier", "\U000F1099"},
    {"air-purifier", "\U000F0D44"},
    {"alarm", "\U000F0020"},
    {"arrow-left", "\U000F004D"},
    {"arrow-right", "\U000F0054"},
    {"battery", "\U000F0079"},
    {"bed", "\U000F02E3"},
    {"bell", "\U000F009A"},
    {"blinds", "\U000F00AC"},
    {"calendar", "\U000F00ED"},
    {"car", "\U000F010B"},
    {"cctv", "\U000F07AE"},
    {"ceiling-fan", "\U000F1797"},
    {"ceiling-light", "\U000F0769"},
    {"check", "\U000F012C"},
    {"chevron-down", "\U000F0140"},
    {"chevron-up", "\U000F0143"},
    {"clock-outline", "\U000F0150"},
    {"close", "\U000F0156"},
    {"coffee", "\U000F0176"},
    {"cog", "\U000F0493"},
    {"curtains", "\U000F1846"},
    {"door", "\U000F081A"},
    {"door-closed", "\U000F081B"},
    {"door-open", "\U000F081C"},
    {"fan", "\U000F0210"},
    {"fan-off", "\U000F081D"},
    {"fire", "\U000F0238"},
    {"flash", "\U000F0241"},
    {"floor-lamp", "\U000F08DD"},
    {"garage", "\U000F06D9"},
    {"heart", "\U000F02D1"},
    {"home", "\U000F02DC"},
    {"home-outline", "\U000F06A1"},
    {"lamp", "\U000F06B5"},
    {"leaf", "\U000F032A"},
    {"led-strip-variant", "\U000F1051"},
    {"lightbulb", "\U000F0335"},
    {"lightbulb-group", "\U000F1253"},
    {"lightbulb-off", "\U000F0E4F"},
    {"lock", "\U000F033E"},
    {"lock-open", "\U000F033F"},
    {"minus", "\U000F0374"},
    {"motion-sensor", "\U000F0D91"},
    {"music", "\U000F075A"},
    {"pause", "\U000F03E4"},
    {"play", "\U000F040A"},
    {"plus", "\U000F0415"},
    {"power", "\U000F0425"},
    {"power-off", "\U000F0902"},
    {"radiator", "\U000F0438"},
    {"radiator-off", "\U000F0AD8"},
    {"robot-vacuum", "\U000F070D"},
    {"shower", "\U000F09A0"},
    {"skip-next", "\U000F04AD"},
    {"skip-previous", "\U000F04AE"},
    {"sleep", "\U000F04B2"},
    {"snowflake", "\U000F0717"},
    {"sofa", "\U000F04B9"},
    {"speaker", "\U000F04C3"},
    {"star", "\U000F04CE"},
    {"stop", "\U000F04DB"},
    {"television", "\U000F0502"},
    {"thermometer", "\U000F050F"},
    {"thermostat", "\U000F0393"},
    {"timer-outline", "\U000F051B"},
    {"toggle-switch", "\U000F0521"},
    {"toggle-switch-off", "\U000F0522"},
    {"volume-high", "\U000F057E"},
    {"volume-off", "\U000F0581"},
    {"washing-machine", "\U000F072A"},
    {"water-percent", "\U000F058E"},
    {"weather-cloudy", "\U000F0590"},
    {"weather-night", "\U000F0594"},
    {"weather-rainy", "\U000F0597"},
    {"weather-sunny", "\U000F0599"},
    {"wifi", "\U000F05A9"},
    {"window-shutter", "\U000F111C"},
    {"window-shutter-open", "\U000F111E"},
};

// "mdi:fan" or "fan" -> the glyph, or "" when the icon is not compiled in
inline const char *icon(const std::string &name) {
  const char *n = name.c_str();
  if (strncmp(n, "mdi:", 4) == 0) n += 4;
  if (!*n) return "";
  for (const auto &i : ICONS)
    if (strcmp(i.name, n) == 0) return i.glyph;
  return "";
}

// Whether a slot's value reads as "on", which the screens draw in the accent colour.
// Home Assistant sends only text, so an empty value or one meaning off ("Off", "Uit",
// "Closed", "Idle", "Schedule", ...) is off and anything else on.
inline bool is_on(const std::string &value) {
  static const char *const OFF[] = {"", "off", "uit", "closed", "dicht", "idle",
                                    "standby", "paused", "schedule", "eco", "-"};
  std::string v;
  for (char c : value) v += (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
  for (const char *o : OFF)
    if (v == o) return false;
  return true;
}

}  // namespace buttonplus
