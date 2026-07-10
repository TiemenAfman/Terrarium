"""
Agents - Pixlet/Tronbyt-compatibele app voor het 64x32 matrix display.

Toont hoeveel Claude-agents er draaien en hoeveel er klaar zijn. Leest de laatste
waarde uit de Adafruit IO-feed 'agent' (waar Claude zelf naartoe pusht), net als de
Terrarium-app dat met de 'terrarium'-feed doet.

Verwachte feed-value (JSON-string):
  {"running": 2, "done": 5, "updated": "14:32", "tokens": 3600000}

Het optionele veld 'tokens' (totaal aantal tokens) verschijnt rechtsonder, afgekort
(bijv. 3.6K, 211M). Ontbreekt het, dan wordt er niets getoond.

RUN kleurt amber zodra er iets draait (groen als 0). DONE is groen.

Zet je Adafruit IO-key in het dashboardveld 'Adafruit IO key' (of kopieer de
DEFAULT_KEY-regel uit terrarium.star hierheen als je 'm hardcoded wilt).
"""

load("encoding/json.star", "json")
load("http.star", "http")
load("render.star", "render")
load("schema.star", "schema")

# --- Adafruit IO (cloud-feed waar Claude naartoe pusht) ---------------------
AIO_BASE = "https://io.adafruit.com"
DEFAULT_USER = "TiemenA"
DEFAULT_FEED = "agent"
DEFAULT_KEY = ""  # GEHEIM: niet in code; vul in via dashboardveld 'Adafruit IO key'

# --- Kleuren ----------------------------------------------------------------
GREEN = "#6FCF97"   # titel + 'done'
GRAY = "#8AA0A8"    # labels
AMBER = "#FFB020"   # 'running' als er iets draait
CYAN = "#3EC6FF"
RED = "#FF3B30"     # geen data
WHITE = "#FFFFFF"

# =============================================================================
# HELPERS
# =============================================================================

def as_int(v):
    """Waarde naar int; None/leeg -> None."""
    if v == None:
        return None
    return int(v)

def _abbr(v, div, suffix):
    """Deel v door div, rond af op 1 decimaal en laat een .0 weg."""
    tenths = (v * 10 + div // 2) // div  # afgerond op 1 decimaal
    whole = tenths // 10
    dec = tenths % 10
    if dec == 0:
        return "%d%s" % (whole, suffix)
    return "%d.%d%s" % (whole, dec, suffix)

def fmt_tokens(v):
    """Afgekort tokenaantal: <1e3 = getal zelf, dan x.xK / x.xM / x.xG.
    None bij ontbrekende waarde. Voorbeelden: 3600 -> '3.6K', 211000000 -> '211M'."""
    if v == None:
        return None
    if v < 0:
        v = 0
    if v < 1000:
        return str(v)
    if v < 1000000:
        return _abbr(v, 1000, "K")
    if v < 1000000000:
        return _abbr(v, 1000000, "M")
    return _abbr(v, 1000000000, "G")

def metric_row(label, value, color):
    """Label (grijs) + getal (gekleurd)."""
    return render.Row(
        cross_align = "center",
        children = [
            render.Text(content = label, font = "tb-8", color = GRAY),
            render.Box(width = 4, height = 1),
            render.Text(content = value, font = "tb-8", color = color),
        ],
    )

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
                render.Text(content = sub, font = "tb-8", color = GRAY),
            ],
        ),
    )

# =============================================================================
# MAIN
# =============================================================================

def fetch_data(config):
    """Haal de laatste feed-value op uit Adafruit IO en json.decode 'm."""
    user = config.get("aio_username", DEFAULT_USER).strip()
    key = config.get("aio_key", DEFAULT_KEY).strip()
    if not (user and key):
        return None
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

def main(config):
    data = fetch_data(config)
    if data == None:
        return message("Agents", "geen data", RED)

    running = as_int(data.get("running"))
    done = as_int(data.get("done"))
    updated = data.get("updated", "")
    tokens_str = fmt_tokens(as_int(data.get("tokens")))

    run_str = "--" if running == None else str(running)
    done_str = "--" if done == None else str(done)
    run_color = AMBER if (running != None and running > 0) else GREEN

    title = render.Marquee(
        width = 64,
        child = render.Text(content = "Claude agents", font = "tb-8", color = GREEN),
    )

    rows = [
        title,
        metric_row("RUN", run_str, run_color),
        metric_row("DONE", done_str, GREEN),
    ]

    # Onderste regel: 'updated' links, totaal tokens rechtsonder (afgekort, grijs).
    updated_txt = render.Text(content = updated, font = "tb-8", color = GRAY)
    tokens_txt = render.Text(content = tokens_str, font = "tb-8", color = GRAY) if tokens_str != None else None
    if updated and tokens_txt != None:
        rows.append(render.Row(
            expanded = True,
            main_align = "space_between",
            children = [updated_txt, tokens_txt],
        ))
    elif tokens_txt != None:
        rows.append(render.Row(
            expanded = True,
            main_align = "end",
            children = [tokens_txt],
        ))
    elif updated:
        rows.append(updated_txt)

    return render.Root(
        child = render.Padding(
            pad = (2, 0, 2, 0),
            child = render.Column(
                expanded = True,
                main_align = "start",
                cross_align = "start",
                children = rows,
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
                desc = "Naam van de feed waar de agent-status naartoe wordt gepusht",
                icon = "rss",
                default = DEFAULT_FEED,
            ),
        ],
    )
