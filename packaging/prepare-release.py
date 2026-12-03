#!/usr/bin/env python3
"""Prepare a new version for the store: python3 packaging/prepare-release.py 1.0.1

Run it from the repo root. It
  * sets "version" in packaging/app-builder.json the version in app/version.h (shown by --version and the update check),
  * turns on the "network" permission (the store update check downloads the public package list),
  * adds the new screenshots (packaging/screenshots/06-chat.png, 07-stats.png, 08-settings.png) if they exist,
  * adds one sentence about the new features to the store description (once),
  * checks the store limits it knows about (summary <= 80 characters).
It only edits those two files. Nothing is committed or published. Then build the .deb and run `czdev publish`.
"""
import json, re, sys, os

if len(sys.argv) != 2 or not re.fullmatch(r"\d+\.\d+\.\d+", sys.argv[1]):
    sys.exit("usage: prepare-release.py MAJOR.MINOR.PATCH   (for example 1.0.1)")
ver = sys.argv[1]
cfg_path, src_path = "packaging/app-builder.json", "app/version.h"
for p in (cfg_path, src_path):
    if not os.path.exists(p):
        sys.exit(f"{p} not found: run this from the root of the repo")

cfg = json.load(open(cfg_path))
old = cfg.get("version")
cfg["version"] = ver
store = cfg["store"]

shots = store.setdefault("screenshots", [])
for s in ("packaging/screenshots/06-chat.png", "packaging/screenshots/07-stats.png", "packaging/screenshots/08-settings.png"):
    if os.path.exists(s) and s not in shots:
        shots.append(s)

marker = "Chat with nearby players"
if marker not in store.get("description", ""):
    store["description"] = store["description"].rstrip() + (
        " Chat with nearby players over radio (with a block option), see lifetime statistics, "
        "tune sound, LED and Eco mode in Settings, keep an eye on the battery, and check the store for updates "
        "(it only downloads the public package list; nothing about you is sent).")

invite = "https://discord.gg/FWJcjj6DQK"
if invite not in store.get("description", ""):
    store["description"] = store["description"].rstrip() + (
        " Join the Civ Zero community on Discord for tips, neighbour meetups and exclusive in-game codes: " + invite)

perms = store.setdefault("permissions", {})
perms["network"] = True

summary = store.get("summary", "")
if len(summary) > 80:
    sys.exit(f"store summary is {len(summary)} characters; the store allows 80")
if not store.get("share_code") or len(store["share_code"]) != 4:
    sys.exit("store.share_code must be exactly 4 letters/digits")
if any(v.startswith("TODO") for v in (store.get("source_repo", ""), store["author"].get("github", ""), store["author"].get("display_name", ""))):
    sys.exit("app-builder.json still has TODO placeholders; update it from GitHub first (git pull)")

json.dump(cfg, open(cfg_path, "w"), indent=2, ensure_ascii=False)
open(cfg_path, "a").write("\n")

text = open(src_path).read()
new, n = re.subn(r'kAppVersion = "\d+\.\d+\.\d+"', f'kAppVersion = "{ver}"', text)
if n != 1:
    sys.exit("could not find kAppVersion in app/version.h")
open(src_path, "w").write(new)

print(f"version {old} -> {ver}")
print(f"screenshots: {len(shots)}   description: {len(store['description'])} characters   summary: {len(summary)}/80")
print("Next: build the .deb, then: czdev publish --deb build/civ-zero_%s_arm64.deb" % ver)
