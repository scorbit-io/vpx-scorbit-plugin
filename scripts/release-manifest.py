#!/usr/bin/env python3
"""Writes SHA256SUMS and manifest.json for a release (SB-6001, SB-7349).

The installer reads manifest.json from the CDN's latest/ folder, so it carries everything it needs:
the version, the VPX build the plugin was compiled against, and per platform the file, its download
URL and its sha256. The pin comes from cmake/vpx_headers.cmake, so the manifest cannot disagree
with what was built. The release workflow uploads each file to the URL written here.

usage: release-manifest.py <dist-dir> <version>
"""
import hashlib, json, pathlib, re, sys, zipfile

CDN = "https://cdn.scorbit.io/downloads/vpx-scorbit-plugin"

dist, version = pathlib.Path(sys.argv[1]), sys.argv[2]
root = pathlib.Path(__file__).resolve().parent.parent
pins = (root / "cmake" / "vpx_headers.cmake").read_text()


def pin(name):
    m = re.search(rf'^set\({name} "([^"]+)"\)', pins, re.M)
    if not m:
        sys.exit(f"cmake/vpx_headers.cmake has no {name}")
    return m.group(1)


prefix = f"vpx-scorbit-plugin-{version}-"
zips = sorted(dist.glob(f"{prefix}*.zip"))
if not zips:
    sys.exit(f"no {prefix}*.zip in {dist}")

def zipped_version(z):
    with zipfile.ZipFile(z) as f:
        try:
            cfg = f.read("scorbit/plugin.cfg").decode("utf-8")
        except KeyError:
            sys.exit(f"{z.name} has no scorbit/plugin.cfg")
    m = re.search(r'^version = "([^"]+)"\r?$', cfg, re.M)
    return m.group(1) if m else None


assets, sums = [], []
for z in zips:
    # The installer refuses a zip whose plugin.cfg disagrees with manifest.json as damaged.
    if (found := zipped_version(z)) != version:
        sys.exit(f"{z.name}: scorbit/plugin.cfg version is {found}, the manifest says {version}")
    digest = hashlib.sha256(z.read_bytes()).hexdigest()
    sums.append(f"{digest}  {z.name}")
    assets.append({
        "platform": z.name[len(prefix):-len(".zip")],
        "file": z.name,
        "url": f"{CDN}/{version}/{z.name}",
        "sha256": digest,
    })

manifest = {
    "version": version,
    "vpx_plugin_api_commit": pin("VPX_PLUGIN_API_COMMIT"),
    # The plugin API has no version handshake: older VPX builds corrupt memory at table start.
    "vpx_min_revision": int(pin("VPX_PINNED_REVISION")),
    "assets": assets,
}
(dist / "SHA256SUMS").write_text("\n".join(sums) + "\n")
(dist / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
print(json.dumps(manifest, indent=2))
