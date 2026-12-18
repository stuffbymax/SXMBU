#!/usr/bin/env python3
"""SGBU friends helper - only ever run when the user enables an integration.

Usage: sgbu-friends.py steam|discord
Prints one line per entry:  state|name|activity
  state: me | online | offline | playing | unknown | info | error

Steam   - Friend names come from Steam's own local cache (localconfig.vdf).
          Presence needs a Steam Web API key (SGBU_STEAM_API_KEY) and a public
          friends list; it is read through Valve's official Web API.
          No Steam password is ever requested or stored.
Discord - Discord offers no supported API for a launcher to read a user's
          friend list. The only supported, authentication-free source is a
          server's public Widget (enable it in Server Settings > Widget and
          put the server id in SGBU_DISCORD_SERVER).
"""
import glob, json, os, re, sys, urllib.parse, urllib.request

HOME = os.path.expanduser("~")
STEAM_ROOTS = [HOME + "/.steam/steam", HOME + "/.local/share/Steam",
               HOME + "/.var/app/com.valvesoftware.Steam/.local/share/Steam"]
TIMEOUT = 8


def out(state, name, extra=""):
    print("%s|%s|%s" % (state, str(name).replace("|", "/").replace("\n", " "), str(extra).replace("|", "/")))


def get_json(url):
    req = urllib.request.Request(url, headers={"User-Agent": "SGBU-XMB"})
    with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
        return json.load(r)


def steam_user():
    """(steamid64, persona name) of the most recent Steam login, or (None, None)."""
    for root in STEAM_ROOTS:
        p = root + "/config/loginusers.vdf"
        if not os.path.exists(p):
            continue
        text = open(p, errors="replace").read()
        for m in re.finditer(r'"(\d{17})"\s*\{(.*?)\n\s*\}', text, re.S):
            body = m.group(2)
            if re.search(r'"MostRecent"\s*"1"', body):
                n = re.search(r'"PersonaName"\s*"([^"]*)"', body)
                return m.group(1), (n.group(1) if n else None)
    return None, None


def steam_cached_friends(steamid):
    """Names from localconfig.vdf: {steamid64: name}. Works offline, no presence."""
    res = {}
    if not steamid:
        return res
    acct = int(steamid) - 76561197960265728
    for root in STEAM_ROOTS:
        p = "%s/userdata/%d/config/localconfig.vdf" % (root, acct)
        if not os.path.exists(p):
            continue
        text = open(p, errors="replace").read()
        m = re.search(r'"friends"\s*\{', text)
        if not m:
            continue
        depth, i, start = 1, m.end(), m.end()
        while i < len(text) and depth:
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        block = text[start:i - 1]
        for fm in re.finditer(r'"(\d{5,10})"\s*\{(.*?)\n\t\t\}', block, re.S):
            n = re.search(r'"(?:NameNew|name)"\s*"([^"]*)"', fm.group(2))
            if n:
                res[str(int(fm.group(1)) + 76561197960265728)] = n.group(1)
    return res


def steam():
    sid, persona = steam_user()
    if not sid:
        out("info", "Steam has not been run on this account yet")
        return
    key = os.environ.get("SGBU_STEAM_API_KEY", "").strip()
    cached = steam_cached_friends(sid)
    if not key:
        out("me", persona or "Steam user", "")
        out("info", "Set a Steam Web API key in Integration Settings to see presence")
        for name in sorted(cached.values(), key=str.lower):
            out("unknown", name)
        return
    try:
        q = lambda base, **kw: get_json(base + "?" + urllib.parse.urlencode(dict(key=key, **kw)))
        ids = [f["steamid"] for f in q("https://api.steampowered.com/ISteamUser/GetFriendList/v1/",
                                        steamid=sid, relationship="friend")["friendslist"]["friends"]]
        players = {}
        for i in range(0, len(ids) + 1, 100):
            chunk = ([sid] + ids)[i:i + 100] if i == 0 else ids[i - 1:i + 99]
            if not chunk:
                continue
            for p in q("https://api.steampowered.com/ISteamUser/GetPlayerSummaries/v2/",
                       steamids=",".join(chunk))["response"]["players"]:
                players[p["steamid"]] = p
    except Exception as e:  # network, bad key, private friends list ...
        out("error", "Steam Web API unavailable: %s" % e)
        for name in sorted(cached.values(), key=str.lower):
            out("unknown", name)
        return
    me = players.get(sid, {})
    out("me", me.get("personaname", persona or "Steam user"), me.get("gameextrainfo", ""))
    for fid in ids:
        p = players.get(fid)
        if not p:
            continue
        game = p.get("gameextrainfo", "")
        state = "playing" if game else ("online" if p.get("personastate", 0) > 0 else "offline")
        out(state, p.get("personaname", fid), game)


def discord():
    sid = os.environ.get("SGBU_DISCORD_SERVER", "").strip()
    if not sid.isdigit():
        out("info", "Discord has no friend-list API for third-party apps")
        out("info", "Optional: set a Discord Server ID whose Widget is enabled")
        return
    try:
        data = get_json("https://discord.com/api/guilds/%s/widget.json" % sid)
    except Exception as e:
        out("error", "Discord widget unavailable (is the Widget enabled?): %s" % e)
        return
    out("me", data.get("name", "Discord server"), "")
    for m in data.get("members", []):
        game = (m.get("game") or {}).get("name", "")
        out("playing" if game else "online", m.get("username", "?"), game)


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else ""
    {"steam": steam, "discord": discord}.get(which, lambda: out("error", "usage: sgbu-friends.py steam|discord"))()
