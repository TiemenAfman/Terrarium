#pragma once
// -----------------------------------------------------------------------------
// Sjabloon voor de configuratie.
// Kopieer dit bestand naar "config.h" en vul je eigen gegevens in.
//   include/config.example.h  ->  include/config.h
// config.h staat in .gitignore zodat je WiFi-wachtwoord niet in git belandt.
// -----------------------------------------------------------------------------

// --- WiFi -------------------------------------------------------------------
#define WIFI_SSID      "JOUW_WIFI"
#define WIFI_PASSWORD  "JOUW_WACHTWOORD"

// --- Locatie (voor zonsopkomst/-ondergang) ----------------------------------
// Standaard: regio Groningen. Pas aan naar jouw exacte locatie.
// Coordinaten vind je bijv. via Google Maps (rechtermuisklik -> coordinaten).
#define LATITUDE   53.2
#define LONGITUDE  6.5

// --- I2C / SHT31-D temperatuur+vochtigheidssensor ---------------------------
#define PIN_I2C_SDA  21     // SDA -> GPIO21
#define PIN_I2C_SCL  22     // SCL -> GPIO22
#define SHT31_ADDR   0x44   // standaard adres (0x45 als ADDR-pin naar 3V3)

// --- WS2812B LED-strip ------------------------------------------------------
#define PIN_LED_STRIP    33   // datapin -> DIN van de strip (let op pijlrichting)
#define NUM_LEDS         30   // AANTAL LEDs op je strip -> pas aan naar jouw strip!
#define STRIP_BRIGHTNESS_PCT 40   // helderheid in % (1-100)

// --- Nachtdimmer (bijv. kinderkamer) ----------------------------------------
// Tussen START en END (lokale tijd) wordt de helderheid begrensd op MAX_PCT%.
#define NIGHT_DIM_START_HOUR  19   // vanaf 19:00
#define NIGHT_DIM_END_HOUR     8   // tot 08:00
#define NIGHT_DIM_MAX_PCT     15   // max helderheid (% van 255) in dit venster

// --- Fade / timing ----------------------------------------------------------
#define FADE_DURATION_MIN 30         // duur van de zon-fade in MINUTEN (rond op/ondergang)
#define POLL_INTERVAL_MS  3600000UL  // hoe vaak zontijden verversen (ms). 3600000 = 1 uur

// --- Webserver --------------------------------------------------------------
#define MDNS_HOSTNAME  "terrarium"   // bereikbaar via http://terrarium.local

// --- OTA (draadloos uploaden) -----------------------------------------------
#define OTA_PASSWORD  ""             // leeg = geen wachtwoord; anders vereist bij OTA-upload

// --- Adafruit IO (cloud-push) -----------------------------------------------
// Zodat een server BUITEN je thuisnetwerk (bijv. het matrix-display) de data
// kan lezen: de ESP pusht z'n /data-JSON als 1 waarde naar een AIO-feed.
// Leeg laten (of op de placeholder) = pushen uitgeschakeld.
// Aanmaken: account op io.adafruit.com -> feed "terrarium" -> key via "My Key".
#define AIO_USERNAME  "JOUW_AIO_USERNAME"
#define AIO_KEY       "JOUW_AIO_KEY"
#define AIO_FEED      "terrarium"     // feed-key
#define PUSH_INTERVAL_MS  60000UL     // hoe vaak naar de cloud pushen (ms). 60000 = 1 min
