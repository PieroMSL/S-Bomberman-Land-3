"""Fetch project-local Ghidra, matching R5900 extension, and portable JDK."""
import hashlib
import json
from pathlib import Path
import shutil
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent / 'toolchain'


def api(url):
    request = urllib.request.Request(url, headers={'User-Agent': 'Bomberman-local-port-analysis'})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def fetch(asset):
    ROOT.mkdir(parents=True, exist_ok=True)
    target = ROOT / asset['name']
    if not target.exists() or target.stat().st_size != asset['size']:
        temporary = target.with_suffix('.part')
        print('Downloading ' + asset['name'], flush=True)
        request = urllib.request.Request(asset['browser_download_url'], headers={'User-Agent': 'Bomberman-local-port-analysis'})
        with urllib.request.urlopen(request, timeout=120) as response, temporary.open('wb') as stream:
            shutil.copyfileobj(response, stream, 1024 * 1024)
        if temporary.stat().st_size != asset['size']:
            raise ValueError('Download size mismatch')
        temporary.replace(target)
    with target.open('rb') as stream:
        sha = hashlib.file_digest(stream, 'sha256').hexdigest()
    expected = asset.get('digest')
    if expected and expected != 'sha256:' + sha:
        raise ValueError('Release digest mismatch')
    return target, sha


def unpack(path, destination):
    with zipfile.ZipFile(path) as archive:
        for name in archive.namelist():
            resolved = (destination / name).resolve()
            if not resolved.is_relative_to(destination.resolve()):
                raise ValueError('ZIP path escapes destination')
        archive.extractall(destination)


if __name__ == '__main__':
    ghidra = api('https://api.github.com/repos/NationalSecurityAgency/ghidra/releases/tags/Ghidra_12.1.4_build')
    gh_asset = next(a for a in ghidra['assets'] if a['name'].endswith('.zip'))
    extension = api('https://api.github.com/repos/chaoticgd/ghidra-emotionengine-reloaded/releases/latest')
    version = gh_asset['name'].split('_PUBLIC')[0]
    ext_asset = next(a for a in extension['assets'] if a['name'].startswith(version + '_PUBLIC'))
    java = api('https://api.github.com/repos/adoptium/temurin21-binaries/releases/latest')
    java_asset = next(a for a in java['assets'] if a['name'].startswith('OpenJDK21U-jdk_x64_windows_hotspot_') and a['name'].endswith('.zip'))
    receipt = []
    for asset in [gh_asset, java_asset]:
        path, sha = fetch(asset)
        unpack(path, ROOT)
        receipt.append(dict(name=asset['name'], sha256=sha, url=asset['browser_download_url']))
    gh_dir = ROOT / (version + '_PUBLIC')
    ext_path, sha = fetch(ext_asset)
    unpack(ext_path, gh_dir / 'Ghidra/Extensions')
    receipt.append(dict(name=ext_asset['name'], sha256=sha, url=ext_asset['browser_download_url']))
    (ROOT / 'receipt.json').write_text(json.dumps(receipt, indent=2), encoding='utf-8')
    print('Portable analysis tools ready', flush=True)
