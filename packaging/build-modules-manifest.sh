#!/usr/bin/env bash
set -euo pipefail

# Generates dist/modules-manifest.json for GitHub Releases with exact SHA-256 checksums.
# Usage: ./packaging/build-modules-manifest.sh [owner/repo] [tag]

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
REPO="${1:-Vi-En/Harmonious}"
TAG="${2:-latest}"
OUT="${DIST_DIR}/modules-manifest.json"

if [[ "${TAG}" == "latest" ]]; then
    BASE_URL="https://github.com/${REPO}/releases/latest/download"
else
    BASE_URL="https://github.com/${REPO}/releases/download/${TAG}"
fi

mkdir -p "${DIST_DIR}"

python3 - "${DIST_DIR}" "${BASE_URL}" "${OUT}" << 'PYEOF'
import hashlib, json, os, sys

dist_dir, base_url, out_path = sys.argv[1], sys.argv[2], sys.argv[3]

specs = [
    {
        "id": "soulseek",
        "file": "harmonious-module-soulseek.tar.gz",
        "name": "Soulseek (Headless Nicotine+)",
        "version": "1.0.0",
        "license": "GPL-3.0-or-later",
        "description": "Search, downloads, uploads, shared folders, wishlists, and user browsing via embedded headless pynicotine."
    },
    {
        "id": "remix",
        "file": "harmonious-module-remix.tar.gz",
        "name": "Remix Studio (4-Stem ONNX)",
        "version": "1.0.0",
        "license": "MIT",
        "description": "Native ONNX Runtime + htdemucs 4-stem separation (Vocals, Drums, Bass, Other) with lossless FLAC caching."
    }
]

modules = []
for s in specs:
    fp = os.path.join(dist_dir, s["file"])
    sha = ""
    size_bytes = 0
    if os.path.isfile(fp):
        h = hashlib.sha256()
        with open(fp, "rb") as f:
            for chunk in iter(lambda: f.read(1024 * 1024), b""):
                h.update(chunk)
        sha = h.hexdigest()
        size_bytes = os.path.getsize(fp)
    modules.append({
        "id": s["id"],
        "name": s["name"],
        "version": s["version"],
        "license": s["license"],
        "description": s["description"],
        "url": f"{base_url}/{s['file']}",
        "sha256": sha,
        "size_bytes": size_bytes
    })

with open(out_path, "w", encoding="utf-8") as f:
    json.dump({"schema_version": 1, "modules": modules}, f, indent=2)
    f.write("\n")

print(f"==> Wrote {out_path} ({len(modules)} module entries)")
PYEOF
