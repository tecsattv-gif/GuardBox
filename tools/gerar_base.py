#!/usr/bin/env python3
"""Compacta a base do SpeedGuard (ramo "data") da Europa em main/base.bin.

Uso: gerar_base.py <pasta com radars/ parks/ meta.json> <saida base.bin>
Formato (little-endian) em main/base.h. As regras (tipo, limite, via, nomes)
são as mesmas de juntar_radares/juntar_parks em main/radar.c.
"""
import json, os, re, struct, sys

LA0, LA1, LO0, LO1 = 34, 72, -26, 46      # zona coberta (cantos dos pedaços de 2 graus)


def num(o, k, d):
    v = o.get(k)
    if isinstance(v, bool):
        return d
    if isinstance(v, (int, float)):
        return int(v)
    if isinstance(v, str):
        m = re.match(r"\s*([+-]?\d+)", v)
        return int(m.group(1)) if m else 0
    return d


def txt(o, k):
    v = o.get(k)
    return v if isinstance(v, str) else None


def eh_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def via(o):
    rd = o.get("rd")
    r0 = rd[0] if isinstance(rd, list) and rd else None
    if not r0 or (eh_num(r0.get("d")) and r0["d"] > 40):
        return -1, 0
    return num(r0, "b", -1), 1 if num(r0, "o", 0) else 0


def flags_h(cam):
    s = open(cam, encoding="utf-8").read()
    return {n: int(v, 0) for n, v in re.findall(r"\b(PK_\w+)\s*(?:=|\s)\s*(0x[0-9a-fA-F]+|\d+)", s)}


def main(src, out):
    F = flags_h(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "main", "radar.h"))
    date = int(json.load(open(f"{src}/meta.json"))["date"].replace("-", ""))
    tiles, rads, parks, nomes, pos = [], [], [], bytearray(), {}
    for la in range(LA0, LA1, 2):
        for lo in range(LO0, LO1, 2):
            r0, p0 = len(rads), len(parks)
            cam = f"{src}/radars/{la}_{lo}.json"
            for o in json.load(open(cam)) if os.path.exists(cam) else []:
                t = o.get("tags") or {}
                if txt(t, "section") == "end" or not eh_num(o.get("lat")) or not eh_num(o.get("lon")):
                    continue
                tipo = {"traffic_signals": 3, "average_speed": 2}.get(txt(t, "enforcement"), 0)
                lim = num(t, "maxspeed", 0)
                rb, mu = via(o)
                rads.append(struct.pack("<iihhBBBB", round(o["lat"] * 1e6), round(o["lon"] * 1e6),
                                        num(o, "td", -1), rb, mu, tipo, lim if 0 < lim < 200 else 0, 0))
            cam = f"{src}/parks/{la}_{lo}.json"
            for o in json.load(open(cam)) if os.path.exists(cam) else []:
                if not eh_num(o.get("a")) or not eh_num(o.get("o")):
                    continue
                t = o.get("t") or {}
                hw = txt(t, "highway")
                nome = txt(t, "name") or {"services": "Área de serviço", "rest_area": "Área de descanso"}.get(hw, "Park de camiões")
                nome = nome.encode()[:39].decode("utf-8", "ignore").encode()
                fl = 0
                for k, f in (("toilets", "PK_WC"), ("shower", "PK_DUCHE"), ("fuel", "PK_COMBUST"),
                             ("restaurant", "PK_RESTAUR"), ("food", "PK_RESTAUR")):
                    v = txt(t, k)
                    if v is not None and v != "no":
                        fl |= F[f]
                if hw == "services":
                    fl |= F["PK_COMBUST"]
                if txt(t, "fee") == "yes":
                    fl |= F["PK_SEGURO"]
                if nome not in pos:
                    pos[nome] = len(nomes)
                    nomes += nome + b"\0"
                rb, mu = via(o)
                parks.append(struct.pack("<iihBBI", round(o["a"] * 1e6), round(o["o"] * 1e6), rb, mu, fl, pos[nome]))
            if len(rads) > r0 or len(parks) > p0:
                tiles.append(struct.pack("<hhIIII", la, lo, r0, len(rads) - r0, p0, len(parks) - p0))
    if len(rads) < 20000 or len(parks) < 20000:
        sys.exit(f"base pequena demais: {len(rads)} radares, {len(parks)} parks")
    cab = struct.pack("<4sIIIIIhhhh", b"GBB1", date, len(tiles), len(rads), len(parks), len(nomes), LA0, LA1, LO0, LO1)
    b = cab + b"".join(tiles) + b"".join(rads) + b"".join(parks) + bytes(nomes)
    open(out, "wb").write(b)
    print(f"{out}: {len(tiles)} pedaços, {len(rads)} radares, {len(parks)} parks, {len(b)} bytes, base de {date}")


main(sys.argv[1], sys.argv[2])
