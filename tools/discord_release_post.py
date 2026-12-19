"""Post a GitHub release to Discord through a webhook, with every change of this release.

Used by .github/workflows/discord-release.yml. Reads release.json (`gh release view --json name,body,url`), keeps the
notes up to "Install or update" (older releases: "Everything this release includes"), and spreads them over as many embeds as Discord allows: 4096
characters an embed, 6000 for the whole message. When the notes are longer, bullets are cut to their first sentence,
the longest first, so every change still shows by name.

    WEBHOOK=<url> [ROLE=<role id>] [EDIT_MESSAGE=<message id>] python tools/discord_release_post.py release.json
    python tools/discord_release_post.py release.json --print      # show the embeds, post nothing

EDIT_MESSAGE rewrites an earlier post by the same webhook instead of posting a new one.
"""
import json
import os
import re
import sys
import urllib.request

EMBED_MAX = 4000      # Discord allows 4096 in a description; keep room for the "…" marks
TOTAL_MAX = 5700      # 6000 for all embeds together, titles included


def paragraphs(body: str) -> list[str]:
    body = body.replace("\r\n", "\n")
    body = re.split(r"^## (?:Everything this release includes|Install or update)", body, flags=re.M)[0]
    body = re.sub(r"\A\s*# .*\n", "", body).strip()
    # Notes are wrapped at 120 columns: join wrapped lines back into paragraphs and bullets.
    body = re.sub(r"\n(?!\n|- |\* |#|\d+\. )[ \t]*", " ", body)
    body = re.sub(r"^#{2,} (.*)$", r"**\1**", body, flags=re.M)
    body = re.sub(r"^[-*] ", "• ", body, flags=re.M)
    return [p.strip() for p in re.split(r"\n+", body) if p.strip()]


def first_sentence(p: str) -> str:
    # Keep the bold lead and the sentence after it; a sentence ends at ". " outside backticks.
    m = re.match(r"(• \*\*.+?\*\*\s*.*?[.;:](?=\s|$))", p)
    short = m.group(1) if m else p[:200]
    return short if len(short) < len(p) else p


def fit(paras: list[str], budget: int) -> list[str]:
    paras = list(paras)
    while sum(len(p) + 2 for p in paras) > budget:
        # Shorten the longest bullet that can still be shortened.
        order = sorted(range(len(paras)), key=lambda i: -len(paras[i]))
        for i in order:
            # A bullet with no sentence end comes back cut at 200 characters; adding " …" can make it no shorter, and
            # a bullet cut once must not be cut again, or this loop never ends.
            s = first_sentence(paras[i])
            short = s.rstrip(".;:") + " …"
            if s != paras[i] and len(short) < len(paras[i]) and not paras[i].endswith(" …"):
                paras[i] = short
                break
        else:
            # Nothing left to shorten: drop from the end.
            paras = paras[:-1] + ["…"] if paras[-1] != "…" else paras[:-2] + ["…"]
    return paras


def embeds_for(rel: dict, tag: str) -> list[dict]:
    title = f"📦 {rel.get('name') or tag} is out"
    footer = (f"**Download:** {rel['url']}\n"
              "Already on an earlier version? *F1 › General › Updates* offers it in game.")
    paras = fit(paragraphs(rel["body"]), TOTAL_MAX - len(title) - len(footer))
    paras.append(footer)
    chunks, cur = [], ""
    for p in paras:
        if cur and len(cur) + 2 + len(p) > EMBED_MAX:
            chunks.append(cur)
            cur = p
        else:
            cur = f"{cur}\n\n{p}" if cur else p
    chunks.append(cur)
    out = []
    for i, text in enumerate(chunks):
        e = {"description": text, "color": 0x5865F2}
        if i == 0:
            e.update(title=title, url=rel["url"])
        out.append(e)
    return out


def main() -> None:
    rel = json.load(open(sys.argv[1], encoding="utf-8"))
    tag = os.environ.get("TAG", "")
    embeds = embeds_for(rel, tag)
    if "--print" in sys.argv:
        sys.stdout.reconfigure(encoding="utf-8")
        for e in embeds:
            print(f"--- embed ({len(e['description'])} chars) ---\n{e.get('title', '')}\n{e['description']}")
        print("total", sum(len(e["description"]) + len(e.get("title", "")) for e in embeds))
        return
    role = os.environ.get("ROLE", "").strip()
    msg = {
        "content": f"<@&{role}>" if role else "",
        "allowed_mentions": {"roles": [role] if role else []},
        "embeds": embeds,
    }
    url, method = os.environ["WEBHOOK"], "POST"
    if os.environ.get("EDIT_MESSAGE"):
        url, method = f"{url}/messages/{os.environ['EDIT_MESSAGE']}", "PATCH"
    else:
        msg["username"] = "SLOPPY ADDITIONS"
    req = urllib.request.Request(url, data=json.dumps(msg).encode(), method=method,
                                 headers={"Content-Type": "application/json", "User-Agent": "release-post"})
    urllib.request.urlopen(req).read()
    print("edited" if method == "PATCH" else "posted", tag or rel.get("name"))


if __name__ == "__main__":
    main()
