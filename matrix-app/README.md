# Terrarium — matrix-display app (Pixlet/Tronbyt)

Starlark-app voor het 64×32 LED-matrixdisplay (DeskDisplay / Tronbyt-compatibel).
Toont de live-data van het terrarium:

- **titel** *Phidippus regius* (groen, scrollt)
- **temperatuur** (SHT31-D) — amber, wordt **rood met `!`** buiten de drempels
- **luchtvochtigheid** (SHT31-D) — cyaan, wordt **rood met `!`** buiten de drempels

## Hoe de data binnenkomt (Adafruit IO)

De renderende server draait buiten je thuisnetwerk en kan de ESP (privé-IP) niet
bereiken. Daarom pusht de ESP z'n `/data`-JSON elke minuut naar een **Adafruit
IO-feed**, en leest deze app die feed uit de cloud:

```
ESP (thuisnetwerk) ──push──> Adafruit IO (cloud) ──lees──> matrix-app
```

De app is voorgeconfigureerd met de juiste feed. Config in het dashboard:

- **Adafruit IO gebruikersnaam** — default `TiemenA`
- **Adafruit IO key** — default ingevuld (geheim; kan in het dashboard overschreven)
- **Feed** — default `terrarium`
- **Directe URL (optioneel)** — alleen als je AIO leeg laat én op hetzelfde
  netwerk als de ESP rendert, bijv. `http://192.168.178.114/data`
- **Alarmdrempels** — Temp 20–30 °C, Vocht 50–75 % (aanpasbaar)

> De AIO-key staat als default in `terrarium.star` zodat de app meteen werkt.
> Wil je 'm niet in de code? Zet `DEFAULT_KEY` op `""` en vul de key in het
> dashboard in. Regenereren kan altijd via Adafruit IO → "My Key".

## Installeren op het display

1. Open het DeskDisplay-dashboard → sectie **"Eigen apps"**.
2. Plak de inhoud van [`terrarium.star`](terrarium.star) of upload het bestand.
3. Controleer de config (meestal niets te doen — defaults kloppen).

## Lokaal previewen (dev)

```bash
# tegen de echte AIO-feed (defaults):
pixlet render terrarium.star --magnify 8 -o preview.png

# tegen een directe ESP-URL op hetzelfde netwerk (AIO overslaan):
pixlet render terrarium.star aio_username= aio_key= \
  data_url=http://192.168.178.114/data --magnify 8 -o preview.png
```
