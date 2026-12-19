#include "platform_esp32/config.h"

#include "core/dose.h"

#include "core/brew.h"
#include "core/display_settings.h"
#include "core/schedule.h"

#include <Preferences.h>
#include <cmath>
#include <cstring>

// NVS is initialized by the Arduino-ESP32 core at boot, so we just open the
// namespace per call (cheap, and avoids holding the handle open).
namespace {
constexpr const char* kNamespace = platform::kConfigNamespace;  // see config.h
constexpr char kMacKey[] = "mac";
constexpr char kNameKey[] = "name";
constexpr char kTokenKey[] = "token";
constexpr char kBrightnessKey[] = "bright";
constexpr char kScreenTimeoutKey[] = "scrtimeout";
constexpr char kSaverStyleKey[] = "ssstyle";   // legacy: 0=Logo, 1=Blank
constexpr char kSaverStyle2Key[] = "ssstyle2";  // 0=Logo, 1=Dim, 2=Off
constexpr char kSaverArtKey[] = "ssart";        // Logo artwork: 0=Lion, 1=Apollo, 2=Alternate
constexpr char kSkippedUpdateKey[] = "skipver";
constexpr char kPendingInstallKey[] = "otainst";  // boot-flag install target version
constexpr char kUpdateCheckKey[] = "updchk";   // legacy bool (pre-mode)
constexpr char kUpdateModeKey[] = "updmode";
// Beta channel opt-in. A NEW key rather than a new update_check_mode value on
// purpose: an older firmware (an OTA rollback puts one back unattended) indexes
// its stored cadence straight into a fixed array, so widening that key's range
// would be an out-of-bounds read in a binary we can no longer patch. An unknown
// key, by contrast, is simply never read. Only ever ADD keys here.
constexpr char kBetaChannelKey[] = "updbeta";
constexpr char kClock24Key[] = "clock24";
constexpr char kThemeKey[] = "theme";
constexpr char kFahrenheitKey[] = "fahr";
constexpr char kDropNegFlowKey[] = "dropnegf";
constexpr char kScopeGraphKey[] = "scopegraph";
constexpr char kPerfOverlayKey[] = "perfovl";
constexpr char kClickSoundKey[] = "clicksnd";
constexpr char kReadyChimeKey[] = "rdychime";    // legacy on/off, migrated below
constexpr char kReadyChimeVolKey[] = "rdychimev";  // legacy LINEAR-AMPLITUDE %
constexpr char kReadyChimeUiKey[] = "rdychimeu";   // current: perceptual 0-100
constexpr char kReadyMelodyKey[] = "rdymel";     // warm-up tune: 0 off, 1.. melody
constexpr char kPaddleReminderKey[] = "padrem";  // bit 0 banner, bit 1 chime (absent = 3)
// Out of the box: loud enough to carry, quiet enough that the first warm-up
// after a flash doesn't startle anyone. 80 on the perceptual scale is the same
// loudness the old linear 50 % produced (see migrate_chime_volume).
constexpr int kReadyChimeDefaultVol = 80;
// The dB span the volume setting covers — MUST match kChimeRangeDb in
// sound.cpp, which is what actually applies the curve. Only used to convert
// pre-v0.13 stored values.
constexpr float kReadyChimeRangeDb = 30.0f;

// Convert a legacy LINEAR-amplitude percent to the perceptual 0-100 scale that
// replaced it, preserving how loud the device actually was: the old value was
// used as raw amplitude, so its level in dB is 20*log10(old/100), and the new
// scale is that dB span mapped linearly onto 0-100.
int migrate_chime_volume(int legacy_percent) {
  if (legacy_percent <= 0) return 0;
  if (legacy_percent >= 100) return 100;
  const float db = 20.0f * std::log10(legacy_percent / 100.0f);
  const int v = static_cast<int>(lroundf(100.0f + db / kReadyChimeRangeDb * 100.0f));
  return v < 1 ? 1 : v > 100 ? 100 : v;  // never silence a device that wasn't
}
// The two scale slots' keys. The espresso slot keeps the ORIGINAL names (an
// older build rolled back still finds its scale); the bench slot (ADD, v1.2)
// is the same set suffixed "2". A swap exchanges values between the sets.
struct ScaleKeys {
  const char* mac;
  const char* name;
  const char* partner;
  const char* pending;  // per-unit (config_backup), both slots
  const char* type;     // core::AddrType as uchar (ADD, v1.1)
  // A partner Umbra's battery estimate + drain setting: the blob of
  // core::pack_scale_battery, tagged with the scale's MAC (ADD, v1.3).
  const char* battery;
};
constexpr ScaleKeys kScaleKeys[2] = {
    {"smac", "sname", "sprtnr", "sprpend", "satype", "sbatest"},
    {"smac2", "sname2", "sprtnr2", "sprpend2", "satype2", "sbatest2"},
};
constexpr int kBatteryBlobLen = core::kScaleBatteryBlobLen;
inline const ScaleKeys& keys(core::ScaleSlot slot) {
  return kScaleKeys[slot == core::ScaleSlot::kBench ? 1 : 0];
}
constexpr char kMicraAddrTypeKey[] = "matype";   // the machine's, same encoding (ADD, v1.2)
constexpr char kBenchHomeKey[] = "benchhome";    // bench scale on Home: 0 card / 1 beside graph (ADD, v1.2)
constexpr char kDetailedLogKey[] = "dbglog";      // Detailed log (ADD, v1.3)
constexpr char kDoseEnabledKey[] = "dosen";      // Record dose from the bench scale (ADD, v1.3)
constexpr const char* kDoseContainerKeys[] = {"dosec0", "dosec1"};  // grams (ADD, v1.3; a dosec2 from the
                                                                       // 3-slot beta is left unread)
constexpr char kDefaultDoseKey[] = "dosedef";                            // grams, 0 = off (ADD, v1.3)
constexpr char kDefaultDoseLastKey[] = "dosedeflast";                    // the value the switch restores (ADD, v1.3)
constexpr char kTargetKey[] = "tgtg";
constexpr char kShotModeKey[] = "shotmode";  // LEGACY bool (armed) — migration only
constexpr char kShotMode3Key[] = "shotmd";   // tri-state core::ShotMode as int
constexpr char kOvershootKey[] = "ovshoot";
constexpr char kHintOvershootKey[] = "hintovs";  // unwired stop-hint lag (separate: includes reaction time)
constexpr char kLastUnixKey[] = "lastunix";
constexpr char kReviewHoldKey[] = "revhold";
constexpr char kAutoConnectKey[] = "autoconn";
constexpr char kWiredPaddleKey[] = "wiredpad";
constexpr char kFlushKey[] = "flushs";  // post-shot auto-flush seconds (0 = off)
constexpr char kPadSenseKey[] = "padsense";  // per-UNIT paddle sense GPIO override
constexpr char kPadDriveKey[] = "paddrive";  // per-UNIT paddle drive GPIO override
constexpr char kPadWireKey[] = "padwire";    // per-UNIT paddle wiring (0 auto / 1 Link / 2 cable)
constexpr char kFlushDelayKey[] = "flushd";  // cup-off -> flush pause seconds
constexpr char kLeadInKey[] = "leadin";      // detect-mode preinfusion lead-in seconds
constexpr char kFlowSmoothKey[] = "flowsmth";
constexpr char kShotXGrowKey[] = "shotxgrow";  // shot-graph X-window growth style
constexpr char kScaleBattKey[] = "sbattdisp";  // Home scale battery: icon / percent / both (ADDED v1.0.0-beta.5)
constexpr char kStandbyTimerKey[] = "schasbt";  // Home MICRA card auto-standby countdown (ADDED v1.0.0-beta.5)
constexpr char kWifiEnKey[] = "wifi_en";
constexpr char kWifiSsidKey[] = "ssid";
constexpr char kWifiPassKey[] = "wifipass";
// Static IP (v1.0.0-beta.7, ADDs): mode + the four dotted quads as typed on
// the portal. Travel with the WiFi group in a settings backup.
constexpr char kIpStaticKey[] = "ipstatic";
constexpr char kIpAddrKey[] = "ipaddr";
constexpr char kIpMaskKey[] = "ipmask";
constexpr char kIpGwKey[] = "ipgw";
constexpr char kIpDnsKey[] = "ipdns";
constexpr char kTzKey[] = "tz";
constexpr char kNtpKey[] = "ntp";
constexpr char kNtpEnKey[] = "ntp_en";
// Scheduled on/standby (v1.0). One i32 per day, packed by core::pack_day, so a
// value an older build never reads is inert and a corrupt one sanitizes.
constexpr char kSchedEnKey[] = "schen";
constexpr char kSchedSameKey[] = "schsame";
constexpr char kSchedWarmKey[] = "schwarm";
constexpr char kSchedWarmMinKey[] = "schwarmm";
constexpr char kSchedWarnKey[] = "schwarn";    // cloud-app warning: don't show again
constexpr char kSchedAsbKey[] = "schasb";      // auto-standby on/off (ADDED v1.0.0-beta.4)
constexpr char kSchedAsbMinKey[] = "schasbm";  // ...its minutes after the last shot
constexpr char kSchedDailyKey[] = "schall";    // the "same every day" window
// "schd0".."schd6" = Monday..Sunday, built in schedule_day_key().
constexpr char kSchedDayPrefix[] = "schd";
constexpr char kWelcomeKey[] = "wlcmoff";  // welcome screen: "Don't show again"
}  // namespace

namespace platform {

// Read a string key, returning "" if the namespace or key doesn't exist yet —
// without the ERROR log Preferences::getString() emits on a missing key.
namespace {
std::string read_key(const char* key) {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return "";  // namespace absent
  std::string out;
  if (p.isKey(key)) out = p.getString(key, "").c_str();
  p.end();
  return out;
}
}  // namespace

void Config::begin() {
  // Opening read-write creates the namespace if absent, so later read-only
  // begins (brightness/theme/etc.) don't log "nvs_open failed: NOT_FOUND" on a
  // fresh device. The sentinel key guarantees the namespace persists.
  Preferences p;
  if (p.begin(kNamespace, /*readOnly=*/false)) {
    if (!p.isKey("_init")) p.putBool("_init", true);
    p.end();
  }
}

std::string Config::mac() const { return read_key(kMacKey); }

std::string Config::name() const { return read_key(kNameKey); }

std::string Config::token() const { return read_key(kTokenKey); }

void Config::save(const std::string& mac, const std::string& name) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kMacKey, mac.c_str());
  p.putString(kNameKey, name.c_str());
  // A different machine: its address type is unknown until a connect learns
  // it. Keeping the old one would pin every try to the wrong type.
  p.remove(kMicraAddrTypeKey);
  p.end();
}

void Config::set_token(const std::string& token) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kTokenKey, token.c_str());
  p.end();
}

void Config::clear() {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.remove(kMacKey);
  p.remove(kNameKey);
  p.remove(kTokenKey);  // wipe the secret too
  p.remove(kMicraAddrTypeKey);
  p.end();
}

std::string Config::scale_mac(core::ScaleSlot slot) const { return read_key(keys(slot).mac); }

std::string Config::scale_name(core::ScaleSlot slot) const { return read_key(keys(slot).name); }

bool Config::scale_partner_mode(core::ScaleSlot slot) const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool enabled = p.getBool(keys(slot).partner, false);
  p.end();
  return enabled;
}

int Config::scale_partner_slot() const {
  if (scale_partner_mode(core::ScaleSlot::kEspresso)) return 0;
  if (scale_partner_mode(core::ScaleSlot::kBench)) return 1;
  return -1;
}

bool Config::scale_partner_pending(core::ScaleSlot slot) const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const char* k = keys(slot).pending;
  const bool pending = p.isKey(k) && p.getBool(k, false);
  p.end();
  return pending;
}

void Config::set_scale_partner_pending(core::ScaleSlot slot, bool pending) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (pending) p.putBool(keys(slot).pending, true);
  else p.remove(keys(slot).pending);
  p.end();
}

namespace {
// One slot's stored values, for save/swap.
struct ScaleRecord {
  std::string mac, name;
  bool partner = false;
  uint8_t type = 0;  // 0 = unknown (key absent)
  uint8_t battery[kBatteryBlobLen] = {};
  bool has_battery = false;
};

ScaleRecord read_record(Preferences& p, const ScaleKeys& k) {
  ScaleRecord r;
  if (p.isKey(k.mac)) r.mac = p.getString(k.mac, "").c_str();
  if (p.isKey(k.name)) r.name = p.getString(k.name, "").c_str();
  r.partner = p.getBool(k.partner, false);
  r.type = p.isKey(k.type) ? p.getUChar(k.type, 0) : 0;
  r.has_battery = p.isKey(k.battery) &&
                  p.getBytesLength(k.battery) == static_cast<size_t>(kBatteryBlobLen) &&
                  p.getBytes(k.battery, r.battery, kBatteryBlobLen) ==
                      static_cast<size_t>(kBatteryBlobLen);
  return r;
}

void write_battery(Preferences& p, const ScaleKeys& k, const ScaleRecord& r) {
  if (r.has_battery) p.putBytes(k.battery, r.battery, kBatteryBlobLen);
  else p.remove(k.battery);
}

void write_record(Preferences& p, const ScaleKeys& k, const ScaleRecord& r) {
  if (r.mac.empty()) {
    p.remove(k.mac);
    p.remove(k.name);
    p.remove(k.partner);
    p.remove(k.type);
    p.remove(k.battery);
    return;
  }
  p.putString(k.mac, r.mac.c_str());
  p.putString(k.name, r.name.c_str());
  p.putBool(k.partner, r.partner);
  if (r.type == 0) p.remove(k.type);
  else p.putUChar(k.type, r.type);
  write_battery(p, k, r);
}
}  // namespace

void Config::save_scale(core::ScaleSlot slot, const std::string& mac, const std::string& name,
                        bool partner_mode, core::AddrType addr_type) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  ScaleRecord r;
  // Re-saving the same scale keeps its battery estimate and drain setting;
  // a different scale starts fresh (its tag wouldn't match anyway).
  const ScaleRecord old = read_record(p, keys(slot));
  if (old.mac == mac) {
    std::memcpy(r.battery, old.battery, kBatteryBlobLen);
    r.has_battery = old.has_battery;
  }
  r.mac = mac;
  r.name = name;
  r.partner = partner_mode;
  r.type = static_cast<uint8_t>(addr_type);
  write_record(p, keys(slot), r);
  p.end();
}

void Config::swap_scales() {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  const ScaleRecord a = read_record(p, kScaleKeys[0]);
  const ScaleRecord b = read_record(p, kScaleKeys[1]);
  write_record(p, kScaleKeys[0], b);
  write_record(p, kScaleKeys[1], a);
  // The pairing-prompt flags are per unit and per slot; they follow the scale.
  const bool pa = p.isKey(kScaleKeys[0].pending) && p.getBool(kScaleKeys[0].pending, false);
  const bool pb = p.isKey(kScaleKeys[1].pending) && p.getBool(kScaleKeys[1].pending, false);
  if (pb) p.putBool(kScaleKeys[0].pending, true); else p.remove(kScaleKeys[0].pending);
  if (pa) p.putBool(kScaleKeys[1].pending, true); else p.remove(kScaleKeys[1].pending);
  p.end();
}

core::AddrType Config::scale_addr_type(core::ScaleSlot slot) const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return core::AddrType::kUnknown;
  const char* k = keys(slot).type;
  const uint8_t v = p.isKey(k) ? p.getUChar(k, 0) : 0;
  p.end();
  return v == 1 ? core::AddrType::kPublic
         : v == 2 ? core::AddrType::kRandom
                  : core::AddrType::kUnknown;  // garbage reads as unknown
}

void Config::set_scale_addr_type(core::ScaleSlot slot, core::AddrType type) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (type == core::AddrType::kUnknown) p.remove(keys(slot).type);
  else p.putUChar(keys(slot).type, static_cast<uint8_t>(type));
  p.end();
}

int Config::bench_home_style() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0;
  const int v = p.isKey(kBenchHomeKey) ? p.getInt(kBenchHomeKey, 0) : 0;
  p.end();
  return v < 0 ? 0 : v > 1 ? 1 : v;
}

void Config::set_bench_home_style(int style) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kBenchHomeKey, style < 0 ? 0 : style > 1 ? 1 : style);
  p.end();
}

bool Config::detailed_log() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kDetailedLogKey) ? p.getBool(kDetailedLogKey, false) : false;
  p.end();
  return v;
}

void Config::set_detailed_log(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kDetailedLogKey, on);
  p.end();
}

float Config::default_dose() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0.0f;
  const float v = p.isKey(kDefaultDoseKey) ? p.getFloat(kDefaultDoseKey, 0.0f) : 0.0f;
  p.end();
  return v > 0.0f && v <= 100.0f ? v : 0.0f;  // garbage reads as off
}

float Config::default_dose_last() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0.0f;
  const float v = p.isKey(kDefaultDoseLastKey) ? p.getFloat(kDefaultDoseLastKey, 0.0f) : 0.0f;
  p.end();
  return v > 0.0f && v <= 100.0f ? v : 0.0f;
}

// dosedef keeps its v1.3.0-beta.1 meaning (0 / absent = off, else the grams
// in force); the switch's memory is the ADDED dosedeflast.
void Config::set_default_dose(float grams) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (grams > 0.0f) {
    p.putFloat(kDefaultDoseKey, grams);
    p.putFloat(kDefaultDoseLastKey, grams);
  } else {
    p.remove(kDefaultDoseKey);
  }
  p.end();
}

bool Config::dose_enabled() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kDoseEnabledKey) ? p.getBool(kDoseEnabledKey, false) : false;
  p.end();
  return v;
}

void Config::set_dose_enabled(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kDoseEnabledKey, on);
  p.end();
}

float Config::dose_container(int index) const {
  if (index < 0 || index >= core::kMaxDoseContainers) return 0.0f;
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0.0f;
  const char* k = kDoseContainerKeys[index];
  const float v = p.isKey(k) ? p.getFloat(k, 0.0f) : 0.0f;
  p.end();
  return v > 0.0f && v < 5000.0f ? v : 0.0f;  // garbage reads as empty
}

void Config::set_dose_container(int index, float grams) {
  if (index < 0 || index >= core::kMaxDoseContainers) return;
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (grams > 0.0f) p.putFloat(kDoseContainerKeys[index], grams);
  else p.remove(kDoseContainerKeys[index]);
  p.end();
}

core::AddrType Config::micra_addr_type() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return core::AddrType::kUnknown;
  const uint8_t v = p.isKey(kMicraAddrTypeKey) ? p.getUChar(kMicraAddrTypeKey, 0) : 0;
  p.end();
  return v == 1 ? core::AddrType::kPublic
         : v == 2 ? core::AddrType::kRandom
                  : core::AddrType::kUnknown;
}

void Config::set_micra_addr_type(core::AddrType type) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (type == core::AddrType::kUnknown) p.remove(kMicraAddrTypeKey);
  else p.putUChar(kMicraAddrTypeKey, static_cast<uint8_t>(type));
  p.end();
}

void Config::clear_scale(core::ScaleSlot slot) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  const ScaleKeys& k = keys(slot);
  p.remove(k.mac);
  p.remove(k.name);
  p.remove(k.partner);
  p.remove(k.pending);
  p.remove(k.type);
  p.remove(k.battery);
  p.end();
}

bool Config::scale_battery(core::ScaleSlot slot, core::ScaleBatteryState* state) const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const ScaleRecord r = read_record(p, keys(slot));
  p.end();
  // A blob tagged for another MAC (left by a rolled-back build that re-saved
  // the slot) or of another length is ignored: that scale starts fresh.
  return r.has_battery &&
         core::unpack_scale_battery(r.battery, kBatteryBlobLen, r.mac.c_str(), state);
}

void Config::set_scale_battery(core::ScaleSlot slot, const core::ScaleBatteryState& state) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  ScaleRecord r = read_record(p, keys(slot));
  if (!r.mac.empty()) {  // a slot Forget emptied keeps nothing
    core::pack_scale_battery(state, r.mac.c_str(), r.battery);
    r.has_battery = true;
    write_battery(p, keys(slot), r);
  }
  p.end();
}

float Config::target_weight_g() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 36.0f;
  const float v = p.isKey(kTargetKey) ? p.getFloat(kTargetKey, 36.0f) : 36.0f;
  p.end();
  return v;
}

int64_t Config::last_unix() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0;
  const int64_t v = p.isKey(kLastUnixKey) ? p.getLong64(kLastUnixKey, 0) : 0;
  p.end();
  return v;
}

void Config::set_last_unix(int64_t t) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putLong64(kLastUnixKey, t);
  p.end();
}

float Config::overshoot_g() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 2.0f;
  const float v = p.isKey(kOvershootKey) ? p.getFloat(kOvershootKey, 2.0f) : 2.0f;
  p.end();
  return v;
}

void Config::set_overshoot_g(float grams) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putFloat(kOvershootKey, grams);
  p.end();
}

float Config::hint_overshoot_g() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 2.0f;
  const float v = p.isKey(kHintOvershootKey) ? p.getFloat(kHintOvershootKey, 2.0f) : 2.0f;
  p.end();
  return v;
}

void Config::set_hint_overshoot_g(float grams) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putFloat(kHintOvershootKey, grams);
  p.end();
}

int Config::flow_smooth() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 1;
  const int v = p.isKey(kFlowSmoothKey) ? p.getInt(kFlowSmoothKey, 1) : 1;
  p.end();
  return v;
}

void Config::set_flow_smooth(int level) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kFlowSmoothKey, level);
  p.end();
}

int Config::shot_window_growth() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 2;
  const int v = p.isKey(kShotXGrowKey) ? p.getInt(kShotXGrowKey, 2) : 2;
  p.end();
  return v;
}

void Config::set_shot_window_growth(int mode) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kShotXGrowKey, mode);
  p.end();
}

int Config::scale_battery_style() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0;
  const int v = p.isKey(kScaleBattKey) ? p.getInt(kScaleBattKey, 0) : 0;
  p.end();
  return v;
}

void Config::set_scale_battery_style(int style) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kScaleBattKey, style);
  p.end();
}

bool Config::show_standby_timer() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kStandbyTimerKey) ? p.getBool(kStandbyTimerKey, false) : false;
  p.end();
  return v;
}

void Config::set_show_standby_timer(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kStandbyTimerKey, on);
  p.end();
}

bool Config::auto_connect() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kAutoConnectKey) ? p.getBool(kAutoConnectKey, true) : true;
  p.end();
  return v;
}

void Config::set_auto_connect(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kAutoConnectKey, on);
  p.end();
}

bool Config::wired_paddle() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kWiredPaddleKey) ? p.getBool(kWiredPaddleKey, false) : false;
  p.end();
  return v;
}

void Config::set_wired_paddle(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kWiredPaddleKey, on);
  p.end();
}

int Config::flush_s() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0;
  const int v = p.isKey(kFlushKey) ? p.getInt(kFlushKey, 0) : 0;
  p.end();
  return v;
}

void Config::set_flush_s(int seconds) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kFlushKey, seconds);
  p.end();
}

int Config::paddle_sense_pin() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return -1;
  const int v = p.isKey(kPadSenseKey) ? p.getInt(kPadSenseKey, -1) : -1;
  p.end();
  return v;
}

void Config::set_paddle_sense_pin(int pin) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (pin < 0) {
    p.remove(kPadSenseKey);
  } else {
    p.putInt(kPadSenseKey, pin);
  }
  p.end();
}

int Config::paddle_wiring() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0;
  const int v = p.isKey(kPadWireKey) ? p.getInt(kPadWireKey, 0) : 0;
  p.end();
  return (v < 0 || v > 2) ? 0 : v;
}

void Config::set_paddle_wiring(int wiring) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kPadWireKey, (wiring < 0 || wiring > 2) ? 0 : wiring);
  p.end();
}

int Config::paddle_drive_pin() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return -1;
  const int v = p.isKey(kPadDriveKey) ? p.getInt(kPadDriveKey, -1) : -1;
  p.end();
  return v;
}

void Config::set_paddle_drive_pin(int pin) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (pin < 0) {
    p.remove(kPadDriveKey);
  } else {
    p.putInt(kPadDriveKey, pin);
  }
  p.end();
}

int Config::flush_delay_s() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return core::kFlushDelayDefaultS;
  const int v = p.isKey(kFlushDelayKey) ? p.getInt(kFlushDelayKey, core::kFlushDelayDefaultS)
                                        : core::kFlushDelayDefaultS;
  p.end();
  return v;
}

void Config::set_flush_delay_s(int seconds) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kFlushDelayKey, seconds);
  p.end();
}

int Config::review_hold_s() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 30;
  const int v = p.isKey(kReviewHoldKey) ? p.getInt(kReviewHoldKey, 30) : 30;
  p.end();
  return v;
}

void Config::set_review_hold_s(int seconds) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kReviewHoldKey, seconds);
  p.end();
}

int Config::detect_lead_in_s() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 3;
  const int v = p.isKey(kLeadInKey) ? p.getInt(kLeadInKey, 3) : 3;
  p.end();
  return v;
}

void Config::set_detect_lead_in_s(int seconds) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kLeadInKey, seconds);
  p.end();
}

int Config::shot_mode() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 2;  // kDetect
  int v;
  if (p.isKey(kShotMode3Key)) {
    v = p.getInt(kShotMode3Key, 2);
  } else {
    // Migrate the legacy bool: armed meant kAuto on a wired rig, kDetect
    // otherwise; off meant kManual. Written back on the next set_shot_mode.
    const bool armed = p.isKey(kShotModeKey) ? p.getBool(kShotModeKey, true) : true;
    const bool wired = p.isKey(kWiredPaddleKey) ? p.getBool(kWiredPaddleKey, false) : false;
    v = armed ? (wired ? 1 : 2) : 0;
  }
  p.end();
  return (v < 0 || v > 2) ? 2 : v;
}

void Config::set_shot_mode(int mode) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kShotMode3Key, mode);
  p.end();
}

void Config::set_target_weight_g(float grams) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putFloat(kTargetKey, grams);
  p.end();
}

int Config::brightness() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 100;
  const int v = p.isKey(kBrightnessKey) ? p.getInt(kBrightnessKey, 100) : 100;
  p.end();
  return v;
}

void Config::set_brightness(int percent) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kBrightnessKey, percent);
  p.end();
}

int Config::screen_timeout_min() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 30;
  const int v = p.isKey(kScreenTimeoutKey) ? p.getInt(kScreenTimeoutKey, 30) : 30;
  p.end();
  return v;
}

void Config::set_screen_timeout_min(int minutes) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kScreenTimeoutKey, minutes);
  p.end();
}

std::string Config::skipped_update() const { return read_key(kSkippedUpdateKey); }

void Config::set_skipped_update(const std::string& version) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kSkippedUpdateKey, version.c_str());
  p.end();
}

int Config::update_check_mode() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 1;
  int v = 1;  // default: boot-time only
  if (p.isKey(kUpdateModeKey)) {
    v = p.getInt(kUpdateModeKey, 1);
  } else if (p.isKey(kUpdateCheckKey)) {
    // Migrate the short-lived boolean: off stays off, on becomes boot-only.
    v = p.getBool(kUpdateCheckKey, true) ? 1 : 0;
  }
  p.end();
  return v;
}

void Config::set_update_check_mode(int mode) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kUpdateModeKey, mode);
  p.end();
}

bool Config::beta_channel() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.getBool(kBetaChannelKey, false);
  p.end();
  return v;
}

void Config::set_beta_channel(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kBetaChannelKey, on);
  p.end();
}

std::string Config::pending_install() const { return read_key(kPendingInstallKey); }

void Config::set_pending_install(const std::string& version) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kPendingInstallKey, version.c_str());
  p.end();
}

int Config::screensaver_style() const {
  // The UI's SaverStyle index (Lion/Apollo/Alternate/Dim/Off) is TWO keys here:
  //   ssstyle2  0 = Logo, 1 = Dim, 2 = Off -- every shipped build reads this,
  //             and its range is frozen (NVS add-only rule).
  //   ssart     which Logo artwork: 0 = Lion, 1 = Apollo, 2 = Alternate. Added
  //             with the artwork choice; an older build simply never reads it
  //             and keeps bouncing the lion, so a rollback lands sensibly.
  // "Dim" was inserted at ssstyle2's index 1 when the third style landed,
  // which would have flipped existing "Blank" users (legacy ssstyle index 1)
  // to Dim. So the value moved to ssstyle2 and the legacy key migrates: old 1
  // (Blank) -> 2 (Off). Same pattern as update_check_mode's bool->int move.
  using core::IDisplaySettings;
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return IDisplaySettings::kSaverLion;
  int style = 0;
  if (p.isKey(kSaverStyle2Key)) {
    style = p.getInt(kSaverStyle2Key, 0);
  } else if (p.isKey(kSaverStyleKey)) {
    style = p.getInt(kSaverStyleKey, 0) == 1 ? 2 : 0;
  }
  int art = p.getInt(kSaverArtKey, IDisplaySettings::kSaverLion);
  p.end();
  if (art < 0 || art >= IDisplaySettings::kSaverDim) art = IDisplaySettings::kSaverLion;
  if (style == 1) return IDisplaySettings::kSaverDim;
  if (style == 2) return IDisplaySettings::kSaverOff;
  return art;
}

void Config::set_screensaver_style(int style) {
  using core::IDisplaySettings;
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  if (style == IDisplaySettings::kSaverDim) {
    p.putInt(kSaverStyle2Key, 1);
  } else if (style == IDisplaySettings::kSaverOff) {
    p.putInt(kSaverStyle2Key, 2);
  } else {
    // An artwork: Logo for the old key, and remember which one. Dim/Off leave
    // ssart alone so the artwork choice survives a detour through them.
    p.putInt(kSaverStyle2Key, 0);
    p.putInt(kSaverArtKey, style);
  }
  p.end();
}

bool Config::clock_24h() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kClock24Key) ? p.getBool(kClock24Key, true) : true;
  p.end();
  return v;
}

void Config::set_clock_24h(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kClock24Key, on);
  p.end();
}

int Config::theme() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 0;
  const int v = p.isKey(kThemeKey) ? p.getInt(kThemeKey, 0) : 0;
  p.end();
  return v;
}

void Config::set_theme(int index) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kThemeKey, index);
  p.end();
}

bool Config::use_fahrenheit() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kFahrenheitKey) ? p.getBool(kFahrenheitKey, false) : false;
  p.end();
  return v;
}

void Config::set_use_fahrenheit(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kFahrenheitKey, on);
  p.end();
}

bool Config::drop_negative_flow() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kDropNegFlowKey) ? p.getBool(kDropNegFlowKey, true) : true;
  p.end();
  return v;
}

void Config::set_drop_negative_flow(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kDropNegFlowKey, on);
  p.end();
}

bool Config::scope_graph() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kScopeGraphKey) ? p.getBool(kScopeGraphKey, true) : true;
  p.end();
  return v;
}

void Config::set_scope_graph(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kScopeGraphKey, on);
  p.end();
}

bool Config::perf_overlay() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kPerfOverlayKey) ? p.getBool(kPerfOverlayKey, false) : false;
  p.end();
  return v;
}

void Config::set_perf_overlay(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kPerfOverlayKey, on);
  p.end();
}

bool Config::click_sound() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kClickSoundKey) ? p.getBool(kClickSoundKey, true) : true;
  p.end();
  return v;
}

void Config::set_click_sound(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kClickSoundKey, on);
  p.end();
}

int Config::ready_chime_volume() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return kReadyChimeDefaultVol;
  int v = kReadyChimeDefaultVol;
  if (p.isKey(kReadyChimeUiKey)) {
    v = p.getInt(kReadyChimeUiKey, kReadyChimeDefaultVol);
  } else if (p.isKey(kReadyChimeVolKey)) {
    // Migrate the linear-amplitude percent this setting used before the scale
    // became perceptual: convert so the chime stays exactly as loud as it was.
    v = migrate_chime_volume(p.getInt(kReadyChimeVolKey, 50));
  } else if (p.isKey(kReadyChimeKey)) {
    // Migrate the on/off key this setting shipped as first: off stays off, on
    // keeps the full level it used to play at rather than dropping to the new
    // default — migration preserves what a device was doing.
    v = p.getBool(kReadyChimeKey, true) ? 100 : 0;
  }
  p.end();
  return v < 0 ? 0 : v > 100 ? 100 : v;
}

void Config::set_ready_chime_volume(int percent) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kReadyChimeUiKey, percent < 0 ? 0 : percent > 100 ? 100 : percent);
  p.end();
}

int Config::ready_chime_melody() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 1;
  const int v = p.isKey(kReadyMelodyKey) ? p.getInt(kReadyMelodyKey, 1) : 1;
  p.end();
  // Clamped generously here (the UI clamps to the real melody count) so a
  // stale value from a future firmware can't go negative.
  return v < 0 ? 0 : v;
}

void Config::set_ready_chime_melody(int melody) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kReadyMelodyKey, melody < 0 ? 0 : melody);
  p.end();
}

int Config::paddle_reminder() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return 3;
  const int v = p.isKey(kPaddleReminderKey) ? p.getInt(kPaddleReminderKey, 3) : 3;
  p.end();
  return (v < 0 || v > 3) ? 3 : v;  // core::sanitize_paddle_reminder's rule
}

void Config::set_paddle_reminder(int mode) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kPaddleReminderKey, (mode < 0 || mode > 3) ? 3 : mode);
  p.end();
}

bool Config::wifi_enabled() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kWifiEnKey) ? p.getBool(kWifiEnKey, false) : false;
  p.end();
  return v;
}

void Config::set_wifi_enabled(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kWifiEnKey, on);
  p.end();
}

std::string Config::wifi_ssid() const { return read_key(kWifiSsidKey); }

std::string Config::wifi_password() const { return read_key(kWifiPassKey); }

void Config::save_wifi(const std::string& ssid, const std::string& password) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kWifiSsidKey, ssid.c_str());
  p.putString(kWifiPassKey, password.c_str());  // plaintext, as ESP-IDF's own wifi store
  p.end();
}

void Config::clear_wifi() {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.remove(kWifiSsidKey);
  p.remove(kWifiPassKey);
  p.end();
}

bool Config::static_ip() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kIpStaticKey) ? p.getBool(kIpStaticKey, false) : false;
  p.end();
  return v;
}

std::string Config::static_ip_addr() const { return read_key(kIpAddrKey); }
std::string Config::static_ip_mask() const { return read_key(kIpMaskKey); }
std::string Config::static_ip_gateway() const { return read_key(kIpGwKey); }
std::string Config::static_ip_dns() const { return read_key(kIpDnsKey); }

void Config::save_static_ip(bool on, const std::string& addr, const std::string& mask,
                            const std::string& gateway, const std::string& dns) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kIpStaticKey, on);
  p.putString(kIpAddrKey, addr.c_str());
  p.putString(kIpMaskKey, mask.c_str());
  p.putString(kIpGwKey, gateway.c_str());
  p.putString(kIpDnsKey, dns.c_str());
  p.end();
}

std::string Config::timezone() const {
  const std::string tz = read_key(kTzKey);
  return tz.empty() ? "UTC0" : tz;
}

void Config::set_timezone(const std::string& tz) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kTzKey, tz.c_str());
  p.end();
}

std::string Config::ntp_server() const {
  const std::string host = read_key(kNtpKey);
  return host.empty() ? "pool.ntp.org" : host;
}

void Config::set_ntp_server(const std::string& host) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putString(kNtpKey, host.c_str());
  p.end();
}

bool Config::ntp_enabled() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kNtpEnKey) ? p.getBool(kNtpEnKey, true) : true;
  p.end();
  return v;
}

void Config::set_ntp_enabled(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kNtpEnKey, on);
  p.end();
}


// --- Schedule ----------------------------------------------------------------

namespace {
// Key for one weekday's packed window: "schd0".."schd6"; anything else
// (the wrapper passes -1) is the daily template.
const char* schedule_day_key(int slot, char* buf, size_t len) {
  if (slot < 0 || slot > 6) return kSchedDailyKey;
  snprintf(buf, len, "%s%d", kSchedDayPrefix, slot);
  return buf;
}
}  // namespace

bool Config::welcome_seen() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kWelcomeKey) ? p.getBool(kWelcomeKey, false) : false;
  p.end();
  return v;
}

void Config::set_welcome_seen(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kWelcomeKey, on);
  p.end();
}

bool Config::schedule_enabled() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kSchedEnKey) ? p.getBool(kSchedEnKey, false) : false;
  p.end();
  return v;
}

void Config::set_schedule_enabled(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kSchedEnKey, on);
  p.end();
}

bool Config::schedule_same_daily() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kSchedSameKey) ? p.getBool(kSchedSameKey, true) : true;
  p.end();
  return v;
}

void Config::set_schedule_same_daily(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kSchedSameKey, on);
  p.end();
}

bool Config::schedule_warmup() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return true;
  const bool v = p.isKey(kSchedWarmKey) ? p.getBool(kSchedWarmKey, true) : true;
  p.end();
  return v;
}

void Config::set_schedule_warmup(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kSchedWarmKey, on);
  p.end();
}

int Config::schedule_warmup_min() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return core::kWarmupDefaultMin;
  const int v = p.isKey(kSchedWarmMinKey) ? p.getInt(kSchedWarmMinKey, core::kWarmupDefaultMin)
                                          : core::kWarmupDefaultMin;
  p.end();
  return v;
}

void Config::set_schedule_warmup_min(int minutes) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kSchedWarmMinKey, minutes);
  p.end();
}

bool Config::schedule_auto_standby() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kSchedAsbKey) ? p.getBool(kSchedAsbKey, false) : false;
  p.end();
  return v;
}

void Config::set_schedule_auto_standby(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kSchedAsbKey, on);
  p.end();
}

int Config::schedule_auto_standby_min() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return core::kAutoStandbyDefaultMin;
  const int v = p.isKey(kSchedAsbMinKey) ? p.getInt(kSchedAsbMinKey, core::kAutoStandbyDefaultMin)
                                         : core::kAutoStandbyDefaultMin;
  p.end();
  return v;
}

void Config::set_schedule_auto_standby_min(int minutes) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(kSchedAsbMinKey, minutes);
  p.end();
}

bool Config::schedule_warning_dismissed() const {
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool v = p.isKey(kSchedWarnKey) ? p.getBool(kSchedWarnKey, false) : false;
  p.end();
  return v;
}

void Config::set_schedule_warning_dismissed(bool on) {
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putBool(kSchedWarnKey, on);
  p.end();
}

bool Config::schedule_day_packed(int slot, int32_t& out) const {
  char buf[12];
  const char* key = schedule_day_key(slot, buf, sizeof(buf));
  Preferences p;
  if (!p.begin(kNamespace, /*readOnly=*/true)) return false;
  const bool present = p.isKey(key);
  if (present) out = p.getInt(key, 0);
  p.end();
  return present;
}

void Config::set_schedule_day_packed(int slot, int32_t v) {
  char buf[12];
  const char* key = schedule_day_key(slot, buf, sizeof(buf));
  Preferences p;
  p.begin(kNamespace, /*readOnly=*/false);
  p.putInt(key, v);
  p.end();
}

}  // namespace platform
