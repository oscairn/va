#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Write oscairn-release.json (the release manifest) from the files in a dist directory.

    manifest.py <tag> <distdir> [outfile]
        Plugin release (oscairn.plugin-release 1): builds, licenses, layouts.zip, and
        optional library part (Types/org.oscairn.va/model.json via EXAMPLE_LIBRARY_ID).
    manifest.py --model <conf> <tag> <distdir> [outfile]
        Model package release (oscairn.model-release 1, kind: models, RFC 0052):
        deterministic <LIBRARY_FILE> zip (<TYPE_FOLDER>/<Name>.ova-model/model.json),
        licenses, and oscairn-release.json.
"""
import datetime
import json
import os
import re
import subprocess
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from release_conf import MODEL_DOC, MODEL_SUFFIX, REPO, check_model_bytes, conf, sha256
from version import descriptor

EPOCH = (1980, 1, 1, 0, 0, 0)
PLATFORMS = {'linux-arm64', 'linux-x86_64', 'macos-arm64', 'macos-x86_64', 'windows-x86_64'}


def write_deterministic_zip(out, entries):
    entries = sorted(entries, key=lambda item: item[0])
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        for arcname, full in entries:
            info = zipfile.ZipInfo(arcname, EPOCH)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            with open(full, 'rb') as f:
                z.writestr(info, f.read())


def walk_regular_files(base_dir, rel_to):
    entries = []
    for dirpath, dirnames, filenames in os.walk(base_dir):
        dirnames[:] = sorted(d for d in dirnames if not d.startswith('.'))
        for name in sorted(filenames):
            if name.startswith('.'):
                continue
            full = os.path.join(dirpath, name)
            if os.path.islink(full) or not os.path.isfile(full):
                continue
            rel = os.path.relpath(full, rel_to).replace(os.sep, '/')
            entries.append((rel, full))
    entries.sort(key=lambda item: item[0])
    return entries


def pack_example_library(c, dist):
    """Zip Types/<PACKAGE_ID>/ into an RFC 0050/0052 library part zip."""
    lib_id = c.get('EXAMPLE_LIBRARY_ID', '').strip()
    if not lib_id:
        return None
    version = c['EXAMPLE_LIBRARY_VERSION']
    name = c['EXAMPLE_LIBRARY_NAME']
    types_dir = os.path.join(REPO, 'Types', c['PACKAGE_ID'])
    if not os.path.isdir(types_dir):
        sys.exit(f'manifest.py: {types_dir} not found')
    entries = walk_regular_files(types_dir, REPO)
    if not entries:
        sys.exit(f'manifest.py: {types_dir} has no files')
    filename = f'{lib_id}-{version}.zip'
    out = os.path.join(dist, filename)
    write_deterministic_zip(out, entries)
    return {
        'id': lib_id,
        'version': version,
        'name': name,
        'file': filename,
        'sha256': sha256(out),
        'size': os.path.getsize(out),
    }


def pack_model_library(dist, c):
    """Zip c['SOURCE_DIR'] deterministically as <dist>/<LIBRARY_FILE> under <TYPE_FOLDER>/."""
    src_dir = os.path.join(REPO, c['SOURCE_DIR'])
    if not os.path.isdir(src_dir):
        sys.exit(f"manifest.py: model source directory {src_dir} not found")
    type_folder = c['TYPE_FOLDER'].strip('/')
    entries = []
    seen_folders = set()
    for rel, full in walk_regular_files(src_dir, src_dir):
        parts = rel.split('/')
        if len(parts) < 2 or not parts[0].endswith(MODEL_SUFFIX) or len(parts[0]) <= len(MODEL_SUFFIX):
            sys.exit(f'manifest.py: {rel} is not inside a <name>{MODEL_SUFFIX}/ item folder')
        seen_folders.add(parts[0])
        arcname = f'{type_folder}/{rel}'
        if parts[1] == MODEL_DOC and len(parts) == 2:
            err = check_model_bytes(open(full, 'rb').read(), arcname)
            if err:
                sys.exit(f'manifest.py: {err}')
        entries.append((arcname, full))
    if not entries:
        sys.exit(f'manifest.py: no files found under {src_dir}')
    for folder in sorted(seen_folders):
        if not any(arc == f'{type_folder}/{folder}/{MODEL_DOC}' for arc, _ in entries):
            sys.exit(f'manifest.py: {folder} has no {MODEL_DOC}')
    out = os.path.join(dist, c['LIBRARY_FILE'])
    write_deterministic_zip(out, entries)
    return {
        'file': c['LIBRARY_FILE'],
        'sha256': sha256(out),
        'size': os.path.getsize(out),
    }


def pack_layouts(dist):
    """Zip Layouts/ deterministically as <dist>/layouts.zip with paths relative to Layouts/."""
    root = os.path.join(REPO, 'Layouts')
    if not os.path.isdir(root):
        return None
    entries = walk_regular_files(root, root)
    if not entries:
        return None
    out = os.path.join(dist, 'layouts.zip')
    write_deterministic_zip(out, entries)
    return {
        'file': 'layouts.zip',
        'sha256': sha256(out),
        'size': os.path.getsize(out),
    }


def git(*args):
    return subprocess.run(('git', '-C', REPO) + args, capture_output=True, text=True,
                          check=True).stdout.strip()


def clap_version():
    text = open(os.path.join(REPO, conf()['CLAP_VERSION_FILE']), encoding='utf-8').read()
    v = {k: re.search(rf'#define CLAP_VERSION_{k} (\d+)', text).group(1)
         for k in ('MAJOR', 'MINOR', 'REVISION')}
    return f"{v['MAJOR']}.{v['MINOR']}.{v['REVISION']}"


def write_model_manifest(conf_path, tag, dist, out):
    c = conf(conf_path)
    m = re.fullmatch(re.escape(c['TAG_PREFIX']) + r'v([0-9]+\.[0-9]+\.[0-9]+)', tag)
    if not m:
        sys.exit(f"manifest.py: tag {tag!r} is not {c['TAG_PREFIX']}vX.Y.Z")
    version = m.group(1)

    license_files = []
    for pair in c['LICENSE_FILES'].split():
        path = os.path.join(dist, 'licenses', pair.split('=', 1)[1])
        if not os.path.isfile(path):
            sys.exit(f'manifest.py: {path} missing; run tools/release/licenses.sh first')
        license_files.append({'file': 'licenses/' + pair.split('=', 1)[1], 'sha256': sha256(path)})

    revision = git('rev-parse', 'HEAD')
    if not re.fullmatch(r'[0-9a-f]{40}', revision):
        sys.exit(f'manifest.py: HEAD is not a full commit hash: {revision!r}')

    library = pack_model_library(dist, c)
    models_for = {'id': c['MODELS_FOR_ID']}
    if c.get('MODELS_FOR_VERSION'):
        models_for['version'] = c['MODELS_FOR_VERSION']
    tags = c.get('TAGS', '').split()

    manifest = {
        'format': 'oscairn.model-release',
        'version': 1,
        'kind': 'models',
        'package': {
            'id': c['PACKAGE_ID'],
            'version': version,
            'name': c['PACKAGE_NAME'],
            'summary': c['PACKAGE_SUMMARY'],
        },
        'tags': tags,
        'modelsFor': models_for,
        'library': library,
        'source': {'url': c['SOURCE_URL'], 'revision': revision, 'tag': tag},
        'license': c['LICENSE'],
        'licenseFiles': license_files,
    }
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(manifest, f, indent=2)
        f.write('\n')
    print(f"manifest.py: wrote {out} (model package {c['PACKAGE_ID']} {version}, "
          f"library {library['file']} {library['size']} bytes, commit {revision[:12]}, "
          f"built {datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d})")


def main():
    args = sys.argv[1:]
    if len(args) >= 2 and args[0] == '--model':
        if len(args) not in (4, 5):
            sys.exit('usage: manifest.py --model <conf> <tag> <distdir> [outfile]')
        conf_path, tag, dist = args[1], args[2], args[3]
        out = args[4] if len(args) == 5 else os.path.join(dist, 'oscairn-release.json')
        write_model_manifest(conf_path, tag, dist, out)
        return
    if len(args) not in (2, 3):
        sys.exit('usage: manifest.py [--model <conf>] <tag> <distdir> [outfile]')
    c = conf()
    tag, dist = args[0], args[1]
    out = args[2] if len(args) == 3 else os.path.join(dist, 'oscairn-release.json')

    m = re.fullmatch(re.escape(c['TAG_PREFIX']) + r'v([0-9]+\.[0-9]+\.[0-9]+)', tag)
    if not m:
        sys.exit(f"manifest.py: tag {tag!r} is not {c['TAG_PREFIX']}vX.Y.Z")
    version = m.group(1)

    plugin = descriptor()
    if plugin['version'] != version:
        sys.exit(f"manifest.py: tag {tag} says {version} but the plugin "
                 f"({c['PLUGIN_VERSION_FILE']}) reports {plugin['version']}")

    builds = []
    for name in sorted(os.listdir(dist)):
        m = re.fullmatch(re.escape(c['NAME']) + r'-([a-z0-9_]+-[a-z0-9_]+)\.clap', name)
        if not m:
            continue
        platform = m.group(1)
        if platform not in PLATFORMS:
            sys.exit(f'manifest.py: {name}: platform {platform!r} is not in the accepted set '
                     f'({", ".join(sorted(PLATFORMS))})')
        path = os.path.join(dist, name)
        builds.append({'platform': platform, 'file': name,
                       'sha256': sha256(path), 'size': os.path.getsize(path)})
    if not builds:
        sys.exit(f"manifest.py: no {c['NAME']}-<platform>.clap found in {dist}")

    license_files = []
    for pair in c['LICENSE_FILES'].split():
        path = os.path.join(dist, 'licenses', pair.split('=', 1)[1])
        if not os.path.isfile(path):
            sys.exit(f'manifest.py: {path} missing; run tools/release/licenses.sh first')
        license_files.append({'file': 'licenses/' + pair.split('=', 1)[1], 'sha256': sha256(path)})

    revision = git('rev-parse', 'HEAD')
    if not re.fullmatch(r'[0-9a-f]{40}', revision):
        sys.exit(f'manifest.py: HEAD is not a full commit hash: {revision!r}')
    oscairn_clap = git('ls-tree', 'HEAD', c['OSCAIRN_CLAP_SUBMODULE']).split()[2]  # the submodule's commit

    plugin_row = {'format': 'clap', 'id': plugin['id'], 'version': plugin['version'],
                  'name': plugin['name'], 'kind': c['PLUGIN_KIND']}
    if c.get('OPENS_STATE_FROM'):
        claim_id, _, oldest = c['OPENS_STATE_FROM'].partition(' ')
        if claim_id != plugin['id']:
            sys.exit(f"manifest.py: OPENS_STATE_FROM names {claim_id!r}, the plugin is {plugin['id']!r}")
        plugin_row['opensStateFrom'] = oldest
        if c.get('SOUND_CHANGES'):
            plugin_row['soundChanges'] = c['SOUND_CHANGES']
    elif c.get('SOUND_CHANGES'):
        sys.exit('manifest.py: SOUND_CHANGES without OPENS_STATE_FROM')

    manifest = {
        'format': 'oscairn.plugin-release',
        'version': 1,
        'package': {'id': c['PACKAGE_ID'], 'version': version, 'name': c['PACKAGE_NAME'],
                    'summary': c['PACKAGE_SUMMARY']},
        'plugins': [plugin_row],
        'builds': builds,
        'source': {'url': c['SOURCE_URL'], 'revision': revision, 'tag': tag},
        'license': c['LICENSE'],
        'licenseFiles': license_files,
        'clap': clap_version(),
        'oscairnClap': oscairn_clap,
    }
    example = pack_example_library(c, dist)
    if example:
        manifest['examples'] = [example]
    layouts = pack_layouts(dist)
    if layouts:
        manifest['layouts'] = layouts
    if c.get('INIT_FILE'):
        path = os.path.join(dist, c['INIT_FILE'])
        if not os.path.isfile(path):
            sys.exit(f"manifest.py: {path} missing; run tools/release/init_library.py first")
        manifest['dependencies'] = {'packages': [{'id': c['INIT_LIBRARY_ID'], 'version': version}]}
        manifest['init'] = {'library': {'file': c['INIT_FILE'], 'sha256': sha256(path), 'size': os.path.getsize(path),
                                        'license': c['INIT_LICENSE']},
                            'sound': c['INIT_SOUND']}
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(manifest, f, indent=2)
        f.write('\n')
    print(f"manifest.py: wrote {out} ({len(builds)} build(s), package {version}, "
          f"commit {revision[:12]}, built {datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d})")


if __name__ == '__main__':
    main()
