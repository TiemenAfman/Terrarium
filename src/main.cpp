// =============================================================================
//  Terrarium controller  -  LilyGo / TTGO T7 v1.3 (ESP32)
//  Voor een Phidippus regius terrarium.
//
//  Functies:
//   - WS2812B LED-strip volgt de zon: DAG = wit, NACHT = rood.
//     Rond zonsopkomst/-ondergang een zachte fade van FADE_DURATION_MIN minuten.
//   - SHT31-D sensor: temperatuur + luchtvochtigheid.
//   - Webserver: toont temp, vocht, tijd, dag/nacht-status en de actuele kleur.
//     Bereikbaar op het IP-adres of via http://terrarium.local
//
//  Zontijden komen van sunrise-sunset.org (op basis van LAT/LON in config.h).
//  WiFi wordt gebruikt voor de API, NTP-tijd en de webserver.
// =============================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <Wire.h>
#include <Adafruit_SHT31.h>
#include <FastLED.h>
#include <time.h>
#include <sys/time.h>
#include "esp_sntp.h"

#include "config.h"

// --- Kleuren ----------------------------------------------------------------
static const CRGB COLOR_DAY   = CRGB(255, 255, 255);  // wit  = zon op
static const CRGB COLOR_NIGHT = CRGB(255, 0, 0);      // rood = zon onder

// --- Tijdzone Nederland (incl. automatische zomer-/wintertijd) --------------
static const char* TZ_NL    = "CET-1CEST,M3.5.0,M10.5.0/3";
static const char* NTP_HOST = "pool.ntp.org";
static const char* SUN_API_HOST = "https://api.sunrise-sunset.org/json";

// --- Globale objecten -------------------------------------------------------
static CRGB            leds[NUM_LEDS];
static Adafruit_SHT31  sht31 = Adafruit_SHT31();
static WebServer       server(80);
static Preferences     prefs;

// --- Instelbaar via de webserver (opgeslagen in NVS) ------------------------
static uint8_t g_bright_pct  = STRIP_BRIGHTNESS_PCT;  // helderheid in % (1-100)
static bool    g_manual      = false;             // false = auto (zon), true = handmatig
static CRGB    g_manualColor = CRGB(255, 255, 255);

// Nachtdimmer (instelbaar via de webserver), tijden in minuten sinds middernacht
static int     g_night_start_min = NIGHT_DIM_START_HOUR * 60;
static int     g_night_end_min   = NIGHT_DIM_END_HOUR * 60;
static uint8_t g_night_max_pct   = NIGHT_DIM_MAX_PCT;

// Procent (1-100) -> LEDC duty (0-255)
static uint8_t pct255(uint8_t p) { return (uint8_t)((uint16_t)p * 255 / 100); }

// "HH:MM" <-> minuten sinds middernacht
static int  parseHHMM(const String& s) {
  int h = 0, m = 0;
  if (sscanf(s.c_str(), "%d:%d", &h, &m) >= 1) {
    h = constrain(h, 0, 23);
    m = constrain(m, 0, 59);
    return h * 60 + m;
  }
  return 0;
}
static String fmtHHMM(int mins) {
  char b[6];
  snprintf(b, sizeof(b), "%02d:%02d", mins / 60, mins % 60);
  return String(b);
}

// --- Toestand ---------------------------------------------------------------
static time_t   sunriseUtc  = 0;
static time_t   sunsetUtc   = 0;
static bool     haveSunData = false;
static uint32_t lastPollMs  = 0;
static bool     pollPending = true;

static bool     sensorOk = false;
static float    curTemp  = NAN;
static float    curHum   = NAN;
static uint32_t lastSensorMs = 0;

static float    curFactor = 0.0f;    // 0 = nacht, 1 = dag
static CRGB     curColor  = COLOR_NIGHT;
static uint32_t lastStripMs = 0;

static volatile bool g_ntpSynced = false;   // true zodra NTP minstens 1x gesynct heeft

// =============================================================================
//  Tijd-helpers
// =============================================================================
static time_t utcToEpoch(int year, int mon, int day, int hour, int min, int sec) {
  long y = year;
  if (mon <= 2) y -= 1;
  long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = era * 146097L + (long)doe - 719468L;
  return (time_t)(days * 86400L + hour * 3600L + min * 60L + sec);
}

static time_t parseIso8601Utc(const char* iso) {
  int year, mon, day, hour, min, sec;
  if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &year, &mon, &day, &hour, &min, &sec) != 6) {
    return 0;
  }
  return utcToEpoch(year, mon, day, hour, min, sec);
}

// =============================================================================
//  WiFi + tijd
// =============================================================================
static void connectWifi() {
  Serial.printf("[WiFi] Verbinden met '%s' ", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(MDNS_HOSTNAME);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print('.');
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\n[WiFi] Verbonden, IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("\n[WiFi] Verbinding mislukt (probeer later opnieuw).");
  }
}

// Een epoch >= dit is "realistisch" (na nov 2023); lager = klok nog niet gezet.
static const time_t EPOCH_SANE = 1700000000;

// Wordt door de SNTP-taak aangeroepen zodra NTP de tijd (bij)werkt.
static void onTimeSync(struct timeval* /*tv*/) {
  g_ntpSynced = true;
}

// Bewaar de huidige tijd in flash, zodat we na een herstart verder kunnen tellen.
static void saveEpoch() {
  time_t t = time(nullptr);
  if (t < EPOCH_SANE) return;
  prefs.begin("terra", false);
  prefs.putUInt("epoch", (uint32_t)t);
  prefs.end();
}

// Zet de klok bij het opstarten alvast op de laatst bekende tijd uit flash,
// zodat de tijd meteen loopt (schatting) ook als NTP (nog) niet werkt.
static void seedClockFromNvs() {
  if (time(nullptr) >= EPOCH_SANE) return;   // klok al gezet
  prefs.begin("terra", true);
  uint32_t saved = prefs.getUInt("epoch", 0);
  prefs.end();
  if (saved >= (uint32_t)EPOCH_SANE) {
    struct timeval tv = { (time_t)saved, 0 };
    settimeofday(&tv, nullptr);
    Serial.printf("[TIJD] Klok geschat uit flash (epoch %u) tot NTP corrigeert.\n", saved);
  }
}

static void syncTime() {
  sntp_set_time_sync_notification_cb(onTimeSync);
  configTzTime(TZ_NL, NTP_HOST);   // start NTP op de achtergrond + zet tijdzone
  seedClockFromNvs();              // laat de klok meteen lopen (fallback)

  Serial.print("[NTP] Tijd synchroniseren ");
  uint32_t start = millis();
  while (!g_ntpSynced && millis() - start < 10000) {
    Serial.print('.');
    delay(300);
  }
  struct tm lt;
  if (getLocalTime(&lt, 200)) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &lt);
    Serial.printf("\n[TIJD] %s (%s)\n", buf, g_ntpSynced ? "NTP" : "schatting uit flash");
  } else {
    Serial.println("\n[TIJD] Nog geen tijd; NTP blijft op de achtergrond proberen.");
  }
}

// =============================================================================
//  Zontijden ophalen
// =============================================================================
static bool fetchSunTimes() {
  if (WiFi.status() != WL_CONNECTED) return false;

  String url = String(SUN_API_HOST) +
               "?lat=" + String(LATITUDE, 6) +
               "&lng=" + String(LONGITUDE, 6) +
               "&formatted=0";

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(8000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(client, url)) return false;

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("[API] HTTP-fout: %d\n", code);
    http.end();
    return false;
  }
  String payload = http.getString();
  http.end();

  JsonDocument doc;
  if (deserializeJson(doc, payload)) return false;
  if (strcmp(doc["status"] | "", "OK") != 0) return false;

  time_t sr = parseIso8601Utc(doc["results"]["sunrise"] | "");
  time_t ss = parseIso8601Utc(doc["results"]["sunset"] | "");
  if (sr == 0 || ss == 0) return false;

  sunriseUtc = sr;
  sunsetUtc  = ss;
  haveSunData = true;

  struct tm lt; char b1[16], b2[16];
  localtime_r(&sunriseUtc, &lt); strftime(b1, sizeof(b1), "%H:%M", &lt);
  localtime_r(&sunsetUtc,  &lt); strftime(b2, sizeof(b2), "%H:%M", &lt);
  Serial.printf("[API] Zonsopkomst %s / zonsondergang %s\n", b1, b2);
  return true;
}

// =============================================================================
//  Dag-factor: 0.0 (volledig nacht) .. 1.0 (volledig dag)
//  De overgang duurt FADE_DURATION_MIN minuten, gecentreerd op op-/ondergang.
// =============================================================================
static float computeDayFactor(time_t now) {
  if (!haveSunData || now < 100000) {
    struct tm lt;
    if (getLocalTime(&lt, 50)) return (lt.tm_hour >= 8 && lt.tm_hour < 20) ? 1.0f : 0.0f;
    return 1.0f;  // veilige default: dag
  }

  const long half = (long)FADE_DURATION_MIN * 60L / 2L;   // halve fade in seconden

  if (now >= sunriseUtc - half && now <= sunriseUtc + half) {
    return (float)(now - (sunriseUtc - half)) / (float)(2 * half);      // 0 -> 1
  }
  if (now >= sunsetUtc - half && now <= sunsetUtc + half) {
    return 1.0f - (float)(now - (sunsetUtc - half)) / (float)(2 * half); // 1 -> 0
  }
  if (now > sunriseUtc + half && now < sunsetUtc - half) return 1.0f;    // dag
  return 0.0f;                                                           // nacht
}

static const char* stateLabel(float f) {
  if (f <= 0.01f) return "nacht";
  if (f >= 0.99f) return "dag";
  return "overgang";
}

// =============================================================================
//  Instellingen opslaan/laden (NVS, overleeft herstart/OTA)
// =============================================================================
static void loadSettings() {
  prefs.begin("terra", true);
  g_bright_pct = prefs.getUChar("bripct", STRIP_BRIGHTNESS_PCT);  // nieuwe key: % i.p.v. oude 0-255
  g_manual     = prefs.getBool("man", false);
  uint32_t col = prefs.getUInt("col", 0xFFFFFF);
  g_night_start_min = prefs.getInt("nstartm", NIGHT_DIM_START_HOUR * 60);
  g_night_end_min   = prefs.getInt("nendm", NIGHT_DIM_END_HOUR * 60);
  g_night_max_pct   = prefs.getUChar("nmax", NIGHT_DIM_MAX_PCT);
  prefs.end();
  g_bright_pct   = constrain(g_bright_pct, 1, 100);
  g_night_max_pct = constrain(g_night_max_pct, 1, 100);
  g_manualColor = CRGB((col >> 16) & 0xFF, (col >> 8) & 0xFF, col & 0xFF);
}

static void saveSettings() {
  uint32_t col = ((uint32_t)g_manualColor.r << 16) |
                 ((uint32_t)g_manualColor.g << 8) | g_manualColor.b;
  prefs.begin("terra", false);
  prefs.putUChar("bripct", g_bright_pct);
  prefs.putBool("man", g_manual);
  prefs.putUInt("col", col);
  prefs.putInt("nstartm", g_night_start_min);
  prefs.putInt("nendm", g_night_end_min);
  prefs.putUChar("nmax", g_night_max_pct);
  prefs.end();
}

// =============================================================================
//  Nachtdimmer: begrens 's nachts (bijv. kinderkamer) de helderheid
// =============================================================================
static bool nightDimActive() {
  struct tm lt;
  if (!getLocalTime(&lt, 50)) return false;   // zonder tijd niet dimmen (NTP synct snel)
  int cur = lt.tm_hour * 60 + lt.tm_min;
  int s = g_night_start_min, e = g_night_end_min;
  if (s == e) return false;
  if (s < e) return (cur >= s && cur < e);
  return (cur >= s || cur < e);               // venster over middernacht (bijv. 19:00..08:00)
}

// Effectieve helderheid (0-255 voor de LEDs): ingesteld %, 's nachts begrensd.
static uint8_t effectiveBrightness() {
  uint8_t pct = g_bright_pct;
  if (nightDimActive() && pct > g_night_max_pct) pct = g_night_max_pct;
  return pct255(pct);
}

// =============================================================================
//  Strip bijwerken
// =============================================================================
static void updateStrip() {
  time_t now = time(nullptr);
  curFactor = computeDayFactor(now);   // altijd berekenen (voor de dag/nacht-status)
  if (g_manual) {
    curColor = g_manualColor;
  } else {
    curColor = blend(COLOR_NIGHT, COLOR_DAY, (uint8_t)lroundf(curFactor * 255.0f));
  }
  FastLED.setBrightness(effectiveBrightness());
  fill_solid(leds, NUM_LEDS, curColor);
  FastLED.show();
}

// =============================================================================
//  Sensor uitlezen
// =============================================================================
static void readSensor() {
  if (!sensorOk) {
    if (sht31.begin(SHT31_ADDR)) {
      sensorOk = true;
      Serial.println("[SHT31] Sensor gevonden.");
    } else {
      return;
    }
  }
  float t = sht31.readTemperature();
  float h = sht31.readHumidity();
  if (!isnan(t)) curTemp = t;
  if (!isnan(h)) curHum  = h;
}

// =============================================================================
//  Webserver
// =============================================================================
static const char INDEX_HTML[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html lang="nl">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Terrarium</title>
<style>
  :root { color-scheme: dark; }
  * { box-sizing: border-box; }
  html { -webkit-text-size-adjust:100%; }
  body { margin:0; font-family: system-ui, -apple-system, Segoe UI, Roboto, sans-serif;
         background:#0e1613; color:#e7f0ec; display:flex; justify-content:center;
         min-height:100dvh; -webkit-tap-highlight-color:transparent; }
  /* mobile-first: volle breedte + veilige marges (notch), daarna centreren op groot scherm */
  .wrap { width:100%; padding:20px 16px calc(28px + env(safe-area-inset-bottom));
          padding-left:calc(16px + env(safe-area-inset-left));
          padding-right:calc(16px + env(safe-area-inset-right)); }
  @media (min-width:560px) { .wrap { max-width:520px; padding:24px 18px 40px; } }
  h1 { font-size:1.25rem; font-weight:600; margin:0 0 2px; letter-spacing:.02em; }
  .sub { color:#7fa596; font-size:.85rem; margin-bottom:22px; }
  .hero { display:flex; align-items:center; gap:18px; background:#16211d;
          border:1px solid #22332c; border-radius:16px; padding:20px; margin-bottom:16px; }
  .dot { width:74px; height:74px; border-radius:50%; flex:0 0 auto;
         transition: background .8s, box-shadow .8s; }
  .hero .state { font-size:1.5rem; font-weight:700; text-transform:capitalize; }
  .hero .time { color:#9fc4b6; font-size:.95rem; margin-top:2px; }
  .grid { display:grid; grid-template-columns:1fr 1fr; gap:16px; }
  .card { background:#16211d; border:1px solid #22332c; border-radius:16px; padding:18px; }
  .card .label { color:#7fa596; font-size:.8rem; text-transform:uppercase; letter-spacing:.06em; }
  .card .val { font-size:2rem; font-weight:700; margin-top:6px; }
  .card .val small { font-size:1rem; font-weight:500; color:#9fc4b6; }
  .sun { display:flex; justify-content:space-between; margin-top:16px;
         background:#16211d; border:1px solid #22332c; border-radius:16px; padding:16px 18px; }
  .sun div { text-align:center; flex:1; }
  .sun .label { color:#7fa596; font-size:.75rem; text-transform:uppercase; letter-spacing:.06em; }
  .sun .t { font-size:1.15rem; font-weight:600; margin-top:4px; }
  .foot { text-align:center; color:#557; margin-top:22px; font-size:.75rem; }
  .off { opacity:.4; }
  .ctrl { margin-top:16px; background:#16211d; border:1px solid #22332c; border-radius:16px; padding:6px 18px; }
  .ctrl .r { display:flex; align-items:center; justify-content:space-between; gap:12px; padding:10px 0; }
  .ctrl .r + .r { border-top:1px solid #1e2c26; }
  .ctrl label { color:#9fc4b6; font-size:.9rem; }
  .ctrl select, .ctrl input[type=time] { background:#0e1613; color:#e7f0ec; border:1px solid #2a3d34; border-radius:8px; padding:8px 10px; font-size:1rem; }
  .ctrl .head { color:#7fa596; font-size:.72rem; text-transform:uppercase; letter-spacing:.07em; padding:10px 0 2px; }
  .ctrl input[type=range] { flex:1; max-width:60%; height:32px; accent-color:#6FCF97; }
  .ctrl input[type=color] { width:52px; height:34px; padding:0; border:1px solid #2a3d34; border-radius:8px; background:#0e1613; }
  .ctrl .r.disabled { opacity:.35; }
  .hint { color:#FFB020; font-size:.78rem; text-align:center; margin-top:10px; min-height:1em; }
</style>
</head>
<body>
  <div class="wrap">
    <h1>🕷️ Terrarium</h1>
    <div class="sub">Phidippus regius &middot; dag/nacht-verlichting</div>

    <div class="hero">
      <div class="dot" id="dot"></div>
      <div>
        <div class="state" id="state">–</div>
        <div class="time" id="time">--:--:--</div>
      </div>
    </div>

    <div class="grid">
      <div class="card">
        <div class="label">Temperatuur</div>
        <div class="val" id="temp">--<small> °C</small></div>
      </div>
      <div class="card">
        <div class="label">Luchtvochtigheid</div>
        <div class="val" id="hum">--<small> %</small></div>
      </div>
    </div>

    <div class="sun">
      <div><div class="label">Zonsopkomst</div><div class="t" id="sunrise">--:--</div></div>
      <div><div class="label">Kleur</div><div class="t" id="color">–</div></div>
      <div><div class="label">Zonsondergang</div><div class="t" id="sunset">--:--</div></div>
    </div>

    <div class="ctrl">
      <div class="r">
        <label for="mode">Modus</label>
        <select id="mode">
          <option value="auto">Auto (zon)</option>
          <option value="manual">Handmatig</option>
        </select>
      </div>
      <div class="r" id="colorRow">
        <label for="colorPick">Kleur</label>
        <input type="color" id="colorPick" value="#ffffff">
      </div>
      <div class="r">
        <label for="bri">Helderheid <span id="briVal"></span></label>
        <input type="range" id="bri" min="1" max="100" value="40">
      </div>
      <div class="hint" id="nightHint"></div>
    </div>

    <div class="ctrl">
      <div class="head">Nachtdimmer</div>
      <div class="r"><label for="nstart">Dimmen van</label><input type="time" id="nstart"></div>
      <div class="r"><label for="nend">Dimmen tot</label><input type="time" id="nend"></div>
      <div class="r"><label for="nmax">Max 's nachts <span id="nmaxVal"></span></label>
        <input type="range" id="nmax" min="1" max="100"></div>
    </div>

    <div class="foot" id="foot">verbinden…</div>
  </div>

<script>
var inited = false, briTimer = null, nmaxTimer = null;
function $(id){ return document.getElementById(id); }

function applyMode(mode){
  var manual = mode === 'manual';
  $('colorRow').classList.toggle('disabled', !manual);
  $('colorPick').disabled = !manual;
}
function send(params){ fetch('/set?' + params, {cache:'no-store'}).catch(function(){}); }

async function tick() {
  try {
    const r = await fetch('/data', {cache:'no-store'});
    const d = await r.json();
    $('state').textContent   = d.state;
    $('time').textContent    = d.time;
    $('sunrise').textContent = d.sunrise;
    $('sunset').textContent  = d.sunset;
    $('color').textContent   = d.color;

    const tEl = $('temp'), hEl = $('hum');
    if (d.temp === null) { tEl.classList.add('off'); tEl.innerHTML = '--<small> °C</small>'; }
    else { tEl.classList.remove('off'); tEl.innerHTML = d.temp.toFixed(1) + '<small> °C</small>'; }
    if (d.humidity === null) { hEl.classList.add('off'); hEl.innerHTML = '--<small> %</small>'; }
    else { hEl.classList.remove('off'); hEl.innerHTML = d.humidity.toFixed(1) + '<small> %</small>'; }

    const dot = $('dot');
    dot.style.background = d.color;
    dot.style.boxShadow = '0 0 26px ' + d.color;

    $('nightHint').textContent = d.nightDim ? ('🌙 nachtdimmer actief · max ' + d.nightMaxPct + '%') : '';

    // Slider begrenzen: overdag 1-100%, 's nachts 1-nightMaxPct%
    const bri = $('bri');
    const maxPct = d.nightDim ? d.nightMaxPct : 100;
    bri.max = maxPct;
    if (!inited) {
      inited = true;
      $('mode').value = d.mode; applyMode(d.mode);
      $('colorPick').value = d.color;
      bri.value = Math.min(d.brightness, maxPct);
      $('nstart').value = d.nightStart;
      $('nend').value = d.nightEnd;
      $('nmax').value = d.nightMaxPct;
      $('nmaxVal').textContent = d.nightMaxPct + '%';
    }
    if (parseInt(bri.value) > maxPct) bri.value = maxPct;
    $('briVal').textContent = bri.value + '%';
    $('foot').textContent = (d.timeSynced ? 'live' : 'klok geschat (geen NTP)') + ' · ververst elke 3s';
  } catch (e) {
    $('foot').textContent = 'geen verbinding…';
  }
}

$('mode').addEventListener('change', function(e){ applyMode(e.target.value); send('mode=' + e.target.value); });
$('colorPick').addEventListener('input', function(e){
  $('mode').value = 'manual'; applyMode('manual');
  send('mode=manual&color=' + e.target.value.substring(1));
});
$('bri').addEventListener('input', function(e){
  $('briVal').textContent = e.target.value + '%';
  clearTimeout(briTimer);
  briTimer = setTimeout(function(){ send('brightness=' + e.target.value); }, 120);
});
$('nstart').addEventListener('change', function(e){ send('night_start=' + encodeURIComponent(e.target.value)); });
$('nend').addEventListener('change', function(e){ send('night_end=' + encodeURIComponent(e.target.value)); });
$('nmax').addEventListener('input', function(e){
  $('nmaxVal').textContent = e.target.value + '%';
  clearTimeout(nmaxTimer);
  nmaxTimer = setTimeout(function(){ send('night_max=' + e.target.value); }, 120);
});

tick();
setInterval(tick, 3000);
</script>
</body>
</html>
)HTML";

static void handleRoot() {
  server.send_P(200, "text/html", INDEX_HTML);
}

// Bouwt de /data-JSON (gedeeld door de webserver en de cloud-push).
static String buildDataJson() {
  char timeStr[9] = "--:--:--";
  struct tm lt;
  if (getLocalTime(&lt, 50)) strftime(timeStr, sizeof(timeStr), "%H:%M:%S", &lt);

  char sunriseStr[6] = "--:--", sunsetStr[6] = "--:--";
  if (haveSunData) {
    struct tm t; localtime_r(&sunriseUtc, &t); strftime(sunriseStr, sizeof(sunriseStr), "%H:%M", &t);
    localtime_r(&sunsetUtc, &t); strftime(sunsetStr, sizeof(sunsetStr), "%H:%M", &t);
  }

  char color[8];
  snprintf(color, sizeof(color), "#%02X%02X%02X", curColor.r, curColor.g, curColor.b);

  String json = "{";
  json += "\"temp\":";     json += (sensorOk && !isnan(curTemp)) ? String(curTemp, 2) : String("null"); json += ",";
  json += "\"humidity\":"; json += (sensorOk && !isnan(curHum))  ? String(curHum, 2)  : String("null"); json += ",";
  json += "\"time\":\"";     json += timeStr;    json += "\",";
  json += "\"timeSynced\":"; json += (g_ntpSynced ? "true" : "false"); json += ",";
  json += "\"state\":\"";    json += stateLabel(curFactor); json += "\",";
  json += "\"dayFactor\":";  json += String(curFactor, 3);  json += ",";
  json += "\"color\":\"";    json += color;      json += "\",";
  json += "\"brightness\":"; json += String(g_bright_pct); json += ",";
  json += "\"mode\":\"";     json += (g_manual ? "manual" : "auto"); json += "\",";
  json += "\"nightDim\":";   json += (nightDimActive() ? "true" : "false"); json += ",";
  json += "\"nightStart\":\""; json += fmtHHMM(g_night_start_min); json += "\",";
  json += "\"nightEnd\":\"";   json += fmtHHMM(g_night_end_min);   json += "\",";
  json += "\"nightMaxPct\":"; json += String(g_night_max_pct); json += ",";
  json += "\"sunrise\":\"";  json += sunriseStr; json += "\",";
  json += "\"sunset\":\"";   json += sunsetStr;  json += "\"}";
  return json;
}

static void handleData() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", buildDataJson());
}

// Instellen van helderheid/kleur/modus via ?brightness=..&mode=..&color=RRGGBB
static void handleSet() {
  bool changed = false;

  if (server.hasArg("brightness")) {
    int b = server.arg("brightness").toInt();   // waarde in % (1-100)
    g_bright_pct = (uint8_t)constrain(b, 1, 100);
    changed = true;
  }
  if (server.hasArg("mode")) {
    g_manual = (server.arg("mode") == "manual");
    changed = true;
  }
  if (server.hasArg("color")) {
    String c = server.arg("color");
    if (c.startsWith("#")) c = c.substring(1);
    long v = strtol(c.c_str(), NULL, 16);
    g_manualColor = CRGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    changed = true;
  }
  if (server.hasArg("night_start")) {
    g_night_start_min = parseHHMM(server.arg("night_start"));
    changed = true;
  }
  if (server.hasArg("night_end")) {
    g_night_end_min = parseHHMM(server.arg("night_end"));
    changed = true;
  }
  if (server.hasArg("night_max")) {
    g_night_max_pct = (uint8_t)constrain(server.arg("night_max").toInt(), 1, 100);
    changed = true;
  }

  if (changed) {
    saveSettings();
    updateStrip();
  }
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", buildDataJson());
}

// =============================================================================
//  Adafruit IO cloud-push
//  Zodat een server buiten je LAN de data kan lezen. De volledige /data-JSON
//  wordt als 1 stringwaarde naar de feed gepusht; de matrix-app parseert die.
// =============================================================================
static bool aioConfigured() {
  return strlen(AIO_KEY) > 0 && strcmp(AIO_KEY, "JOUW_AIO_KEY") != 0 &&
         strlen(AIO_USERNAME) > 0 && strcmp(AIO_USERNAME, "JOUW_AIO_USERNAME") != 0;
}

static void pushToAdafruitIO() {
  if (!aioConfigured() || WiFi.status() != WL_CONNECTED) return;

  // Body: {"value":"<escaped /data-JSON>"}  (ArduinoJson escaped netjes)
  String body;
  JsonDocument out;
  out["value"] = buildDataJson();
  serializeJson(out, body);

  String url = "https://io.adafruit.com/api/v2/" + String(AIO_USERNAME) +
               "/feeds/" + String(AIO_FEED) + "/data";

  int code = 0;
  // De TLS-verbinding naar Adafruit faalt af en toe (-1). Daarom tot 4 pogingen,
  // met telkens een frisse TLS-client (robuuster dan hergebruik na een misser).
  for (int attempt = 0; attempt < 4; attempt++) {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(8000);
    if (http.begin(client, url)) {
      http.addHeader("Content-Type", "application/json");
      http.addHeader("X-AIO-Key", AIO_KEY);
      code = http.POST(body);
      http.end();
    } else {
      code = -100;
    }
    if (code == 200 || code == 201) break;
    delay(400);   // even wachten voor een nieuwe TLS-poging
  }

  if (code == 200 || code == 201) {
    Serial.println("[AIO] Data gepusht naar de cloud.");
  } else {
    Serial.printf("[AIO] Push mislukt na retries: HTTP %d\n", code);
  }
}

static void startWebserver() {
  if (MDNS.begin(MDNS_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("[WEB] Bereikbaar via http://%s.local\n", MDNS_HOSTNAME);
  }
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/set", handleSet);
  server.onNotFound([]() { server.send(404, "text/plain", "Niet gevonden"); });
  server.begin();
  Serial.println("[WEB] Webserver gestart op poort 80.");
}

// =============================================================================
//  OTA (draadloos uploaden via 'pio run -e ota -t upload')
// =============================================================================
static void setupOta() {
  ArduinoOTA.setHostname(MDNS_HOSTNAME);
  if (strlen(OTA_PASSWORD) > 0) ArduinoOTA.setPassword(OTA_PASSWORD);

  ArduinoOTA.onStart([]() {
    // Strip uit tijdens de update (voorkomt vreemde kleuren/timing-issues)
    fill_solid(leds, NUM_LEDS, CRGB::Black);
    FastLED.show();
    Serial.println("\n[OTA] Update gestart...");
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    Serial.printf("[OTA] %u%%\r", (progress * 100) / total);
  });
  ArduinoOTA.onEnd([]() { Serial.println("\n[OTA] Klaar, herstarten..."); });
  ArduinoOTA.onError([](ota_error_t error) { Serial.printf("[OTA] Fout %u\n", error); });

  ArduinoOTA.begin();
  Serial.println("[OTA] Gereed voor draadloze uploads.");
}

// =============================================================================
//  setup / loop
// =============================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Terrarium controller ===");

  // LED-strip
  loadSettings();
  FastLED.addLeds<WS2812B, PIN_LED_STRIP, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(effectiveBrightness());
  fill_solid(leds, NUM_LEDS, COLOR_NIGHT);
  FastLED.show();

  // Sensor
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  if (sht31.begin(SHT31_ADDR)) {
    sensorOk = true;
    Serial.println("[SHT31] Sensor gevonden.");
  } else {
    Serial.println("[SHT31] Sensor niet gevonden (blijft proberen).");
  }

  connectWifi();
  syncTime();
  if (fetchSunTimes()) { pollPending = false; lastPollMs = millis(); }
  startWebserver();
  setupOta();

  updateStrip();
}

void loop() {
  ArduinoOTA.handle();
  server.handleClient();

  // WiFi herverbinden indien weggevallen
  if (WiFi.status() != WL_CONNECTED) {
    static uint32_t lastReconnect = 0;
    if (millis() - lastReconnect > 30000) {
      lastReconnect = millis();
      WiFi.reconnect();
    }
  }

  // Zontijden periodiek verversen
  if (pollPending || (millis() - lastPollMs >= POLL_INTERVAL_MS)) {
    if (fetchSunTimes()) pollPending = false;
    lastPollMs = millis();
  }

  // Sensor elke 2 s
  if (millis() - lastSensorMs >= 2000) {
    lastSensorMs = millis();
    readSensor();
  }

  // Strip elke 200 ms bijwerken (fade volgt vanzelf uit de klok)
  if (millis() - lastStripMs >= 200) {
    lastStripMs = millis();
    updateStrip();
  }

  // Data naar de cloud pushen (Adafruit IO), zodat externe servers het kunnen lezen
  static uint32_t lastPushMs = 0;
  static bool firstPush = true;
  if (aioConfigured() && (firstPush || (millis() - lastPushMs >= PUSH_INTERVAL_MS))) {
    firstPush = false;
    lastPushMs = millis();
    pushToAdafruitIO();
  }

  // Tijd bewaren voor de klok-fallback: meteen bij de 1e NTP-sync, daarna elke 10 min
  static uint32_t lastEpochSaveMs = 0;
  static bool epochSavedAfterSync = false;
  if ((g_ntpSynced && !epochSavedAfterSync) || (millis() - lastEpochSaveMs >= 600000UL)) {
    if (g_ntpSynced) epochSavedAfterSync = true;
    lastEpochSaveMs = millis();
    saveEpoch();
  }

  // Statuslog elke 15 s
  static uint32_t lastLog = 0;
  if (millis() - lastLog > 15000) {
    lastLog = millis();
    Serial.printf("[STAT] %-8s factor=%.2f  temp=%.1fC  vocht=%.1f%%\n",
                  stateLabel(curFactor), curFactor,
                  isnan(curTemp) ? 0.0f : curTemp,
                  isnan(curHum)  ? 0.0f : curHum);
  }

  delay(2);
}
