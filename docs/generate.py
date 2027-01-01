#!/usr/bin/env python3
"""Generate LotusGB site pages from data.json and templates.

Usage: python3 generate.py
Reads data.json, template-zh.html, template-en.html next to this script.
Writes index.html and en/index.html. No external dependencies.
Percentages, speedups, and bar widths are computed from data.json.
"""
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent


def fmt(value):
    return f"{value:g}"


def main():
    data = json.loads((HERE / "data.json").read_text(encoding="utf-8"))
    # Both templates describe only passing examples. Reject stale claims
    # before writing either language, including duplicate or unknown rows.
    expected = {"gen1": "GB/GBC", "gen2": "GB/GBC", "gba": "GBA"}
    verified = data["verified"]
    platforms = {row["id"]: row["platform"] for row in verified}
    if len(verified) != len(expected) or platforms != expected:
        raise SystemExit("verified must list gen1, gen2 and gba once on their expected platforms")
    for row in verified:
        if row.get("status") != "pass":
            raise SystemExit(f"cannot publish {row['id']} as verified: expected status 'pass'")

    metrics = {m["id"]: m for m in data["metrics"]}
    values = {
        "version": data["version"],
        "release_date": data["releaseDate"],
        "page_updated": data["pageUpdated"],
        "repo_url": data["links"]["repo"],
        "issues_url": data["links"]["issues"],
        "discussions_url": data["links"]["discussions"],
        "latency_ms": fmt(data["latency"]["simulatedOneWayMs"]),
        "buildbot_link": (
            f' · <a href="{data["links"]["buildbot"]}">buildbot</a>'
            if data["links"].get("buildbot") else ""
        ),
        "bahamut_link": (
            f' · <a href="{data["links"]["bahamut"]}">巴哈姆特</a>'
            if data["links"].get("bahamut") else ""
        ),
    }
    for key in ("gen1", "gen2"):
        m = metrics[key]
        before, after = m["beforeSeconds"], m["afterSeconds"]
        values[f"{key}_before"] = f"{before:.1f}"
        values[f"{key}_after"] = f"{after:.1f}"
        values[f"{key}_percent"] = fmt(round((1 - after / before) * 100))
        values[f"{key}_speedup"] = f"{before / after:.1f}"
        values[f"{key}_bar"] = f"{after / before * 100:.1f}"

    for template_name, output in (
        ("template-zh.html", HERE / "index.html"),
        ("template-en.html", HERE / "en" / "index.html"),
    ):
        html = (HERE / template_name).read_text(encoding="utf-8")
        for name, value in values.items():
            html = html.replace("{{" + name + "}}", str(value))
        if "{{" in html:
            raise SystemExit(f"unfilled placeholder in {template_name}")
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(html, encoding="utf-8")
        print(f"wrote {output}")


if __name__ == "__main__":
    main()
