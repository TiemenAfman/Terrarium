"""
Terrarium - Pixlet/Tronbyt-compatibele app voor het 64x32 matrix display.

Leest de live-data van de Terrarium-ESP (endpoint /data) en toont:
  - titel "Phidippus regius" (kleur = actuele LED-kleur: wit=dag, rood=nacht)
  - temperatuur (SHT31-D)
  - luchtvochtigheid (SHT31-D)
Bij een te lage/hoge temperatuur of luchtvochtigheid kleurt de waarde ROOD
met een "!" ervoor (alarm). De drempels zijn instelbaar in de config.

Configureer 'Data URL' naar het adres van je ESP, bijv:
  http://192.168.178.114/data
(Geef de ESP bij voorkeur een vast DHCP-adres in je router.)
"""

load("encoding/json.star", "json")
load("http.star", "http")
load("render.star", "render")
load("schema.star", "schema")

# --- Adafruit IO (cloud-feed waar de ESP naartoe pusht) ---------------------
AIO_BASE = "https://io.adafruit.com"   # via config 'aio_base' te overschrijven (test)
DEFAULT_USER = "TiemenA"
DEFAULT_FEED = "terrarium"
# De AIO-key is GEHEIM en staat daarom NIET in de code (repo-veilig).
# Vul 'm in via het dashboardveld 'Adafruit IO key' (io.adafruit.com -> 'My Key').
DEFAULT_KEY = ""

# --- Optioneel: directe URL (alleen als AIO leeg is; voor lokaal testen) -----
DEFAULT_URL = ""

# --- Standaard alarmdrempels (Phidippus regius) -----------------------------
DEF_TEMP_MIN = "20"
DEF_TEMP_MAX = "30"
DEF_HUM_MIN = "50"
DEF_HUM_MAX = "75"

# --- Kleuren ----------------------------------------------------------------
GREEN = "#6FCF97"   # titel (soortnaam)
GRAY = "#8AA0A8"    # labels
AMBER = "#FFB020"   # temp (normaal)
CYAN = "#3EC6FF"    # vocht (normaal)
RED = "#FF3B30"     # alarm
WHITE = "#FFFFFF"

# =============================================================================
# HELPERS
# =============================================================================

def to_num(s):
    """Parse config-string naar float; None bij lege/foute invoer."""
    s = s.strip()
    if s == "":
        return None
    return float(s)

def fmt1(v):
    """Float met 1 decimaal (Starlark's % kent geen precisie-verbs)."""
    n = int(v * 10.0 + 0.5)
    return "%d.%d" % (n // 10, n % 10)

def metric_row(label, value, alarm):
    """Label + waarde; bij alarm rood met '!' ervoor."""
    color = RED if alarm else (AMBER if label == "T" else CYAN)
    children = [
        render.Text(content = label, font = "tom-thumb", color = GRAY),
        render.Box(width = 3, height = 1),
    ]
    if alarm:
        children.append(render.Text(content = "!", font = "tb-8", color = RED))
        children.append(render.Box(width = 1, height = 1))
    children.append(render.Text(content = value, font = "tb-8", color = color))
    return render.Row(cross_align = "center", children = children)

def message(title, sub, color):
    """Simpel scherm voor fout/geen-verbinding."""
    return render.Root(
        child = render.Column(
            expanded = True,
            main_align = "center",
            cross_align = "center",
            children = [
                render.Text(content = title, font = "tb-8", color = color),
                render.Box(width = 1, height = 2),
                render.Text(content = sub, font = "tom-thumb", color = GRAY),
            ],
        ),
    )

# =============================================================================
# MAIN
# =============================================================================

def fetch_data(config):
    """Haal de terrariumdata op: uit Adafruit IO indien geconfigureerd, anders
    van een directe URL (lokaal testen). Retourneert een dict of None."""
    user = config.get("aio_username", DEFAULT_USER).strip()
    key = config.get("aio_key", DEFAULT_KEY).strip()

    if user and key:
        base = config.get("aio_base", AIO_BASE).strip()
        feed = config.get("aio_feed", DEFAULT_FEED).strip()
        url = base + "/api/v2/" + user + "/feeds/" + feed + "/data/last"
        resp = http.get(url, headers = {"X-AIO-Key": key}, ttl_seconds = 30)
        if resp.status_code != 200:
            return None
        val = resp.json().get("value")
        if val == None or val == "":
            return None
        return json.decode(val)

    # Fallback: directe URL (alleen bruikbaar op hetzelfde netwerk als de ESP)
    url = config.get("data_url", DEFAULT_URL).strip()
    if not url:
        return None
    resp = http.get(url, ttl_seconds = 15)
    if resp.status_code != 200:
        return None
    return resp.json()

def main(config):
    data = fetch_data(config)
    if data == None:
        return message("Terrarium", "geen data", RED)

    # Titelkleur volgt de LED-kleur, zodat je dag/nacht ziet. Rood zou als
    # alarm kunnen lezen -> bij 'nacht' toch een rustig groen aanhouden.
    title_color = GREEN

    temp = data.get("temp")
    hum = data.get("humidity")

    temp_min = to_num(config.get("temp_min", DEF_TEMP_MIN))
    temp_max = to_num(config.get("temp_max", DEF_TEMP_MAX))
    hum_min = to_num(config.get("hum_min", DEF_HUM_MIN))
    hum_max = to_num(config.get("hum_max", DEF_HUM_MAX))

    temp_alarm = temp != None and (
        (temp_min != None and temp < temp_min) or
        (temp_max != None and temp > temp_max)
    )
    hum_alarm = hum != None and (
        (hum_min != None and hum < hum_min) or
        (hum_max != None and hum > hum_max)
    )

    temp_str = "--" if temp == None else fmt1(temp) + "°"
    hum_str = "--" if hum == None else str(int(hum + 0.5)) + "%"

    # Titel scrollt als 'Phidippus regius' breder is dan het scherm
    title = render.Marquee(
        width = 64,
        child = render.Text(content = "PhidippusRegius", font = "tom-thumb", color = title_color),
    )

    return render.Root(
        child = render.Padding(
            pad = (2, 2, 2, 2),
            child = render.Column(
                expanded = True,
                main_align = "space_between",
                cross_align = "start",
                children = [
                    title,
                    metric_row("T", temp_str, temp_alarm),
                    metric_row("H", hum_str, hum_alarm),
                ],
            ),
        ),
    )

# =============================================================================
# SCHEMA
# =============================================================================

def get_schema():
    return schema.Schema(
        version = "1",
        fields = [
            schema.Text(
                id = "aio_username",
                name = "Adafruit IO gebruikersnaam",
                desc = "Je Adafruit IO username (io.adafruit.com)",
                icon = "user",
                default = DEFAULT_USER,
            ),
            schema.Text(
                id = "aio_key",
                name = "Adafruit IO key",
                desc = "Je AIO key (io.adafruit.com -> 'My Key')",
                icon = "key",
                default = DEFAULT_KEY,
            ),
            schema.Text(
                id = "aio_feed",
                name = "Feed",
                desc = "Naam van de feed waar de ESP naartoe pusht",
                icon = "rss",
                default = DEFAULT_FEED,
            ),
            schema.Text(
                id = "data_url",
                name = "Directe URL (optioneel)",
                desc = "Alleen als je AIO leeg laat en op hetzelfde netwerk als de ESP rendert, bijv. http://192.168.178.114/data",
                icon = "globe",
                default = DEFAULT_URL,
            ),
            schema.Text(
                id = "temp_min",
                name = "Temp. alarm laag (°C)",
                desc = "Alarm als temperatuur hieronder komt",
                icon = "temperatureLow",
                default = DEF_TEMP_MIN,
            ),
            schema.Text(
                id = "temp_max",
                name = "Temp. alarm hoog (°C)",
                desc = "Alarm als temperatuur hierboven komt",
                icon = "temperatureHigh",
                default = DEF_TEMP_MAX,
            ),
            schema.Text(
                id = "hum_min",
                name = "Vocht alarm laag (%)",
                desc = "Alarm als luchtvochtigheid hieronder komt",
                icon = "droplet",
                default = DEF_HUM_MIN,
            ),
            schema.Text(
                id = "hum_max",
                name = "Vocht alarm hoog (%)",
                desc = "Alarm als luchtvochtigheid hierboven komt",
                icon = "droplet",
                default = DEF_HUM_MAX,
            ),
        ],
    )
