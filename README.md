# Terrarium controller

ESP32-firmware (LilyGo / TTGO T7 v1.3) voor een *Phidippus regius* terrarium.

- **WS2812B LED-strip** volgt de echte zonstand op jouw locatie: **wit overdag**
  (zon op), **rood 's nachts** (zon onder), met een zachte **fade van 30 minuten**
  rond zonsopkomst/-ondergang.
- **SHT31-D sensor** meet temperatuur en luchtvochtigheid.
- **Webserver** toont live de temperatuur, luchtvochtigheid, tijd, dag/nacht-status
  en de actuele LED-kleur — op het IP-adres of via `http://terrarium.local`.

Zontijden komen van [sunrise-sunset.org](https://sunrise-sunset.org/api). WiFi wordt
gebruikt voor de API, NTP-tijd (met automatische zomer-/wintertijd) en de webserver.

## Bedrading

### WS2812B LED-strip
| Strip | T7 v1.3 |
|-------|---------|
| **DIN** (data in — let op de pijlrichting op de strip!) | **GPIO33** |
| **5V** | 5V-voeding (bij een paar LEDs mag `5V`/`VBUS` van de T7) |
| **GND** | **GND** (voeding én ESP samen op één massa) |

> **Voeding.** Elke LED trekt tot ~60 mA bij vol wit. Voor meer dan een handvol
> LEDs is een aparte **5V-voeding** nodig. Aanraders: ~330–470 Ω in serie op de
> datalijn en een 1000 µF condensator over 5V/GND bij de strip.

### SHT31-D sensor (I²C)
| SHT31-D | T7 v1.3 |
|---------|---------|
| VIN | **3V3** |
| GND | **GND** |
| SDA | **GPIO21** |
| SCL | **GPIO22** |

> De meeste breakout-bordjes hebben pull-ups aan boord; een kaal chipje heeft
> 4,7k–10k pull-ups naar 3V3 op SDA/SCL nodig. Standaard I²C-adres is `0x44`.

## Instellen

Vul `include/config.h` in (bestaat al met placeholders; zie `config.example.h`):
- `WIFI_SSID` / `WIFI_PASSWORD`
- `LATITUDE` / `LONGITUDE` (standaard regio Groningen)
- `NUM_LEDS` → **het aantal LEDs op jouw strip**
- `STRIP_BRIGHTNESS_PCT` → helderheid in % (1–100), default 40
- **Nachtdimmer** (bijv. kinderkamer): `NIGHT_DIM_START_HOUR`/`NIGHT_DIM_END_HOUR`
  (standaard 19:00–08:00) begrenzen de helderheid tot `NIGHT_DIM_MAX_PCT` % (standaard 15%)
- eventueel `FADE_DURATION_MIN` (fade-duur), pinnen en `MDNS_HOSTNAME`

`config.h` staat in `.gitignore`, zodat je wachtwoord niet in git belandt.

## Bouwen, uploaden & bekijken

```bash
pio run                    # compileren
pio run -t upload          # uploaden via USB
pio run -e ota -t upload   # draadloos uploaden (OTA) via terrarium.local
pio device monitor         # seriële uitvoer (115200 baud)
```

Na verbinden print de monitor het IP-adres. Open dat in je browser, of ga naar
`http://terrarium.local`, voor het live-dashboard (mobile-first).

> **OTA**: draadloos uploaden werkt pas nadat je 1× via USB de firmware hebt
> geflasht. Daarna gebruik je `pio run -e ota -t upload`. Het OTA-adres staat in
> `platformio.ini` (`upload_port = terrarium.local`; val terug op het IP als dat
> niet resolvet). Optioneel wachtwoord via `OTA_PASSWORD` in `config.h`.
>
> Werkt de board-id niet, vervang `board = esp32dev` in `platformio.ini`.

## Dashboard-bediening
Via het dashboard (of rechtstreeks `/set`) stel je in — instellingen worden in
flash (NVS) bewaard en overleven een herstart/OTA:
- **Modus** Auto (volgt de zon) of Handmatig (vaste kleur).
- **Kleur** (in handmatige modus).
- **Helderheid** in **%** (1–100). 's Nachts loopt de slider maar tot het
  nachtmaximum.
- **Nachtdimmer**: van/tot-tijd en max-% instelbaar. Binnen dat venster wordt de
  helderheid begrensd (ideaal voor bijv. een kinderkamer). De `config.h`-waarden
  (`NIGHT_DIM_*`) zijn alleen nog de defaults bij een verse start.

## Webserver-endpoints
- `/` — het dashboard (ververst elke 3 s, mobile-first).
- `/data` — JSON met `temp`, `humidity`, `time`, `state`, `dayFactor`, `color`,
  `brightness` (%), `mode`, `nightDim`, `nightStart`, `nightEnd`, `nightMaxPct`,
  `sunrise`, `sunset` (handig voor eigen integraties/Home Assistant).
- `/set` — instellen via query, bijv.
  `/set?mode=manual&color=00FF66&brightness=80` of `/set?mode=auto` of
  `/set?night_start=19:00&night_end=08:00&night_max=15`.
