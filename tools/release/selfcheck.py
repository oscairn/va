#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Self-check of oscairn-release.json against plugin-release.schema.json or model-release.schema.json.

    selfcheck.py <distdir> [manifest.json]
    selfcheck.py --model <conf> <distdir> [manifest.json]
"""
import json
import os
import re
import sys
import unicodedata
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from release_conf import MODEL_DOC, MODEL_SUFFIX, REPO, check_model_bytes, conf, sha256

ID = r'^[A-Za-z0-9_-]+(\.[A-Za-z0-9_-]+)+$'
SEMVER = r'^[0-9]+\.[0-9]+\.[0-9]+$'
TAG_PATTERN = r'^' + re.escape(conf()['TAG_PREFIX']) + r'v[0-9]+\.[0-9]+\.[0-9]+$'

# name -> (required, {property: (pattern | None, maxlen | None)})
OBJECTS = {
    '': (['format', 'version', 'package', 'plugins', 'builds', 'source', 'license',
          'licenseFiles', 'clap', 'oscairnClap'],
         {'format': ('^oscairn\\.plugin-release$', None), 'version': (None, None),
          'package': (None, None), 'plugins': (None, None), 'builds': (None, None),
          'source': (None, None), 'dependencies': (None, None), 'assets': (None, None),
          'examples': (None, None), 'layouts': (None, None), 'init': (None, None),
          'license': (r'^[A-Za-z0-9.+() -]{1,256}$', None),
          'licenseFiles': (None, None),
          'clap': (SEMVER, None), 'oscairnClap': (r'^[0-9a-f]{7,40}$', None)}),
    'package': (['id', 'version', 'name', 'summary'],
                {'id': (ID, 128), 'version': (SEMVER, 32),
                 'name': (r'^.', 128), 'summary': (r'^.', 500)}),
    'plugins': (['format', 'id', 'version', 'name', 'kind'],
                {'format': ('^clap$', None), 'id': (ID, 128),
                 'version': (r'^[0-9][A-Za-z0-9.+_-]{0,63}$', None),
                 'name': (r'^.', 128), 'kind': ('^synth$|^effect$|^note-effect$', None),
                 'assets': (None, None),
                 'opensStateFrom': (r'^[0-9]{1,9}(\.[0-9]{1,9}){0,3}$', None),
                 'soundChanges': (r'^.', 1000)}),
    'builds': (['platform', 'file', 'sha256', 'size'],
               {'platform': ('^linux-arm64$|^linux-x86_64$|^macos-arm64$|^macos-x86_64$|^windows-x86_64$', None),
                'file': (r'^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$', None),
                'sha256': (r'^[0-9a-f]{64}$', None), 'size': (None, None)}),
    'source': (['url', 'revision', 'tag'],
               {'url': (r'^https://github\.com/oscairn/[A-Za-z0-9._-]+$', None),
                'revision': (r'^[0-9a-f]{40}$', None), 'tag': (TAG_PATTERN, None)}),
    'licenseFiles': (['file', 'sha256'],
                     {'file': (r'^licenses/[A-Za-z0-9][A-Za-z0-9._-]{0,127}$', None),
                      'sha256': (r'^[0-9a-f]{64}$', None)}),
}
ARRAY_BOUNDS = {'plugins': (1, 64), 'builds': (1, 8), 'licenseFiles': (1, 64),
                'assetPart': (0, 64), 'assetRef': (0, 64), 'packages': (0, 64)}
ARRAY_ITEMS = {
    ('', 'plugins'): 'plugins',
    ('', 'builds'): 'builds',
    ('', 'licenseFiles'): 'licenseFiles',
    ('', 'assets'): 'assetPart',
    ('', 'examples'): 'assetPart',
    ('plugins', 'assets'): 'assetRef',
    ('dependencies', 'assets'): 'assetRef',
    ('dependencies', 'packages'): 'packages',
}
NESTED = {'package': 'package', 'source': 'source', 'dependencies': 'dependencies', 'init': 'init', 'library': 'library', 'layouts': 'layouts'}
OBJECTS['layouts'] = (['file', 'sha256', 'size'],
                      {'file': (r'^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$', None),
                       'sha256': (r'^[0-9a-f]{64}$', None),
                       'size': (None, None)})
OBJECTS['dependencies'] = ([], {'assets': (None, None), 'packages': (None, None)})
OBJECTS['packages'] = (['id', 'version'], {'id': (ID, 128), 'version': (r'^[A-Za-z0-9][A-Za-z0-9.+_-]{0,63}$', None)})
OBJECTS['init'] = (['library', 'sound'], {'library': (None, None), 'sound': (r'^[A-Za-z0-9][A-Za-z0-9._:@+/-]{0,255}$', None)})
OBJECTS['library'] = (['file', 'sha256', 'size'], {'file': (OBJECTS['builds'][1]['file'][0], None),
                                                  'sha256': (r'^[0-9a-f]{64}$', None), 'size': (None, None),
                                                  'license': (None, 256)})
OBJECTS['assetRef'] = (['id', 'version'], {'id': (ID, 128), 'version': (r'^[0-9][A-Za-z0-9.+_-]{0,63}$', None)})
OBJECTS['assetPart'] = (['id', 'version', 'name', 'file', 'sha256', 'size'],
                        {'id': (ID, 128), 'version': (r'^[0-9][A-Za-z0-9.+_-]{0,63}$', None),
                         'name': (r'^.', 128),
                         'file': (r'^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$', None), 'sha256': (r'^[0-9a-f]{64}$', None),
                         'size': (None, None), 'license': (r'^[A-Za-z0-9.+() -]{1,256}$', None)})
CONSTS = {'': {'format': 'oscairn.plugin-release', 'version': 1}}


def check_value(name, key, value, pattern, maxlen, path, bad):
    if key in CONSTS.get(name, {}):
        if value != CONSTS[name][key]:
            bad(f'{path}: {value!r} != {CONSTS[name][key]!r}')
        return
    if key == 'size':
        if not isinstance(value, int) or isinstance(value, bool) or not 1 <= value <= 1992294400:
            bad(f'{path}: {value!r} is not an integer in [1, 1992294400]')
        return
    if not isinstance(value, str):
        bad(f'{path}: {value!r} is not a string')
        return
    if maxlen is not None and len(value) > maxlen:
        bad(f'{path}: longer than {maxlen} characters')
    if pattern and not re.match(pattern, value):
        bad(f'{path}: {value!r} does not match {pattern}')


def check_object(name, value, path, bad):
    required, props = OBJECTS[name]
    if not isinstance(value, dict):
        return bad(f'{path}: {value!r} is not an object')
    for key in required:
        if key not in value:
            bad(f'{path}: missing required {key!r}')
    for key, v in value.items():
        if key not in props:
            bad(f'{path}: unknown field {key!r}')
            continue
        if (name, key) in ARRAY_ITEMS:
            item_schema = ARRAY_ITEMS[(name, key)]
            lo, hi = ARRAY_BOUNDS[item_schema]
            if not isinstance(v, list):
                bad(f'{path}: {key} is not an array')
                continue
            if not lo <= len(v) <= hi:
                bad(f'{path}: {key} has {len(v)} items, outside [{lo}, {hi}]')
            for i, e in enumerate(v):
                check_object(item_schema, e, f'{path}.{key}[{i}]', bad)
        elif key in NESTED:
            check_object(NESTED[key], v, f'{path}.{key}', bad)
        else:
            pattern, maxlen = props[key]
            check_value(name, key, v, pattern, maxlen, f'{path}.{key}', bad)


MACHO_MAGICS = (b'\xcf\xfa\xed\xfe', b'\xfe\xed\xfa\xcf',
                b'\xce\xfa\xed\xfe', b'\xfe\xed\xfa\xce',
                b'\xca\xfe\xba\xbe', b'\xca\xfe\xb1\xbf')


def is_macho(path):
    with open(path, 'rb') as f:
        return f.read(4) in MACHO_MAGICS


ELF_MACHINES = {'linux-arm64': 183, 'linux-x86_64': 62}


def elf_machine(path):
    with open(path, 'rb') as f:
        head = f.read(20)
    if head[:4] != b'\x7fELF' or head[4] != 2 or head[5] != 1:
        return None
    return int.from_bytes(head[18:20], 'little')


def check_files(dist, manifest, bad):
    for row in manifest.get('builds', []):
        path = os.path.join(dist, row['file'])
        if not os.path.isfile(path):
            bad(f"builds: {row['file']} not in {dist}")
            continue
        if row['platform'].startswith('macos-') and not is_macho(path):
            bad(f"builds: {row['file']}: a macOS build must be a Mach-O file, not a zip or archive")
        if row['platform'] in ELF_MACHINES and elf_machine(path) != ELF_MACHINES[row['platform']]:
            bad(f"builds: {row['file']}: a {row['platform']} build must be a 64-bit little-endian ELF "
                f"of machine {ELF_MACHINES[row['platform']]}")
        if sha256(path) != row['sha256']:
            bad(f"builds: {row['file']}: sha256 mismatch")
        if os.path.getsize(path) != row['size']:
            bad(f"builds: {row['file']}: size mismatch")
    for row in manifest.get('licenseFiles', []):
        path = os.path.join(dist, row['file'])
        if not os.path.isfile(path):
            bad(f"licenseFiles: {row['file']} not in {dist}")
        elif sha256(path) != row['sha256']:
            bad(f"licenseFiles: {row['file']}: sha256 mismatch")


def check_init(dist, manifest, bad):
    """Verify manifest['init'] and the init library archive (.olib) including Types/<PACKAGE_ID>/model.json."""
    c = conf()
    init = manifest.get('init')
    if not init:
        if c.get('INIT_FILE'):
            bad('init: release.conf has INIT_FILE, but manifest has no init entry')
        return
    library = init.get('library', {})
    if library.get('file') in {os.path.basename(r['file']) for r in manifest.get('builds', []) + manifest.get('licenseFiles', [])}:
        bad(f"init: {library['file']} is also another file of the release")
    path = os.path.join(dist, str(library.get('file')))
    if not os.path.isfile(path):
        return bad(f"init: {library.get('file')} not in {dist}")
    if sha256(path) != library.get('sha256'):
        bad(f"init: {library['file']}: sha256 mismatch")
    if os.path.getsize(path) != library.get('size'):
        bad(f"init: {library['file']}: size mismatch")
    try:
        with zipfile.ZipFile(path) as z:
            held = json.loads(z.read('library.json'))
            names = z.namelist()
            type_path = f"Types/{c['PACKAGE_ID']}/model.json"
            if type_path not in names:
                bad(f'init: missing {type_path}')
            else:
                raw_type = z.read(type_path)
                repo_type = open(os.path.join(REPO, type_path), 'rb').read()
                if raw_type != repo_type:
                    bad(f'init: {type_path} does not match repo')
                tdoc = json.loads(raw_type.decode('utf-8'))
                tid = tdoc.get('id', '')
                expected_folder = f'Items/{tid}'
                if tdoc.get('folder') != expected_folder:
                    bad(f"init: {type_path} folder is {tdoc.get('folder')!r}, expected {expected_folder!r}")
    except (zipfile.BadZipFile, KeyError, ValueError) as e:
        return bad(f"init: {library['file']} is not a library archive: {e}")
    if held.get('id') not in [n.get('id') for n in manifest.get('dependencies', {}).get('packages', [])]:
        bad(f"init: the library is {held.get('id')}, which dependencies.packages does not name")
    if held.get('license') != library.get('license', manifest.get('license')):
        bad(f"init: the library's license is {held.get('license')!r}, not the manifest's")
    source = manifest.get('source', {})
    if held.get('source') != {'url': source.get('url'), 'revision': source.get('revision')}:
        bad("init: the library's source is not the release's url and revision")
    if init.get('sound') not in [i.get('id') for i in held.get('items', [])]:
        bad(f"init: the library has no item {init.get('sound')}")


def check_examples(dist, manifest, bad):
    """Verify manifest['examples'] matches Types/<PACKAGE_ID>/ when EXAMPLE_LIBRARY_ID is configured."""
    c = conf()
    lib_id = c.get('EXAMPLE_LIBRARY_ID', '').strip()
    rows = manifest.get('examples')
    if not lib_id:
        if rows is not None:
            bad('examples: manifest has examples, release.conf has no EXAMPLE_LIBRARY_ID')
        return
    if not rows or len(rows) != 1:
        return bad('examples: release.conf has EXAMPLE_LIBRARY_ID, expected 1 example library part')
    row = rows[0]
    expected_file = f"{lib_id}-{c['EXAMPLE_LIBRARY_VERSION']}.zip"
    if row.get('id') != lib_id or row.get('version') != c['EXAMPLE_LIBRARY_VERSION'] or row.get('file') != expected_file:
        bad(f'examples: manifest entry {row!r} does not match release.conf')
    path = os.path.join(dist, row.get('file', ''))
    if not os.path.isfile(path):
        return bad(f"examples: {row.get('file')} not in {dist}")
    if sha256(path) != row.get('sha256') or os.path.getsize(path) != row.get('size'):
        bad(f"examples: {row.get('file')}: sha256 or size mismatch")
    try:
        with zipfile.ZipFile(path) as z:
            names = z.namelist()
            if not names:
                return bad(f"examples: {row.get('file')} is empty")
            type_path = f"Types/{c['PACKAGE_ID']}/model.json"
            if type_path not in names:
                bad(f'examples: missing {type_path}')
            else:
                try:
                    tdoc = json.loads(z.read(type_path).decode('utf-8'))
                    tid = tdoc.get('id', '')
                    expected_folder = f'Items/{tid}'
                    if tdoc.get('folder') != expected_folder:
                        bad(f"examples: {type_path} folder is {tdoc.get('folder')!r}, expected {expected_folder!r}")
                except Exception as e:
                    bad(f'examples: {type_path} invalid JSON: {e}')
    except zipfile.BadZipFile as e:
        bad(f"examples: {row.get('file')} is not a zip archive: {e}")


def check_layouts(dist, manifest, bad):
    """Verify manifest['layouts'] and dist/layouts.zip match Layouts/ of this commit."""
    root = os.path.join(REPO, 'Layouts')
    repo = {}
    if os.path.isdir(root):
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(d for d in dirnames if not d.startswith('.'))
            for fn in sorted(filenames):
                if fn.startswith('.'):
                    continue
                full = os.path.join(dirpath, fn)
                if not os.path.isfile(full):
                    continue
                rel = os.path.relpath(full, root).replace(os.sep, '/')
                repo[rel] = open(full, 'rb').read()
    row = manifest.get('layouts')
    if not repo:
        if row is not None:
            bad('layouts: manifest has layouts, but Layouts/ has no files')
        return
    if not isinstance(row, dict):
        return bad('layouts: Layouts/ exists in the repo, but manifest has no layouts entry')
    if row.get('file') != 'layouts.zip':
        bad(f"layouts: file is {row.get('file')!r}, expected 'layouts.zip'")
    path = os.path.join(dist, row.get('file', ''))
    if not os.path.isfile(path):
        return bad(f"layouts: {row.get('file')} not in {dist}")
    if sha256(path) != row.get('sha256') or os.path.getsize(path) != row.get('size'):
        bad(f"layouts: {row.get('file')}: sha256 or size mismatch")
    try:
        z = zipfile.ZipFile(path)
    except zipfile.BadZipFile as e:
        return bad(f"layouts: {row.get('file')} is not a zip archive: {e}")
    with z:
        names = z.namelist()
        if not names:
            return bad(f"layouts: {row.get('file')} is empty")
        if len(names) != len(set(names)) or len({n.lower() for n in names}) != len(names):
            bad('layouts: an entry twice, or two differing only in case')
        for n in names:
            if n.startswith('/') or '..' in n.split('/') or '\\' in n or any(seg.startswith('.') for seg in n.split('/')):
                bad(f'layouts: unsafe entry name {n!r}')
        data = {n: z.read(n) for n in names}
        if data != repo:
            bad('layouts: archive entries do not match Layouts/ of this commit')


def dotted(v):
    return tuple(int(x) for x in v.split('.'))


def check_claims(manifest, bad):
    for p in manifest.get('plugins', []):
        opens, changes = p.get('opensStateFrom'), p.get('soundChanges')
        if opens is None and changes is None:
            continue
        if opens is None:
            bad(f"plugins: {p['id']} says soundChanges without opensStateFrom")
            continue
        v = p.get('version', '')
        if not re.fullmatch(r'[0-9]{1,9}(\.[0-9]{1,9}){0,3}', v) or not re.fullmatch(r'[0-9]{1,9}(\.[0-9]{1,9}){0,3}', opens):
            bad(f'plugins: {p["id"]}: opensStateFrom and version must be dotted numbers: {opens!r}, {v!r}')
        elif dotted(opens) > dotted(v):
            bad(f'plugins: {p["id"]}: opensStateFrom {opens} is newer than its version {v}')
        if changes is not None:
            if not isinstance(changes, str) or not changes.strip() or len(changes.encode('utf-8', 'replace')) > 1000:
                bad(f'plugins: {p["id"]}: soundChanges is empty or over 1000 bytes')
            elif any(c != ' ' and unicodedata.category(c)[0] in 'CZ' for c in changes):
                bad(f'plugins: {p["id"]}: soundChanges has a character other than printable text and plain spaces')


def check_model_manifest(dist, manifest, model_conf, bad):
    """Validate an oscairn.model-release v1 manifest (kind: models, RFC 0052)."""
    c = conf(model_conf) if model_conf else None
    req = ['format', 'version', 'kind', 'package', 'tags', 'modelsFor', 'library', 'source', 'license', 'licenseFiles']
    if not isinstance(manifest, dict):
        return bad('manifest: not an object')
    for k in req:
        if k not in manifest:
            bad(f'manifest: missing required {k!r}')
    for k in manifest:
        if k not in req:
            bad(f'manifest: unknown field {k!r}')
    if manifest.get('format') != 'oscairn.model-release':
        bad(f"manifest.format: {manifest.get('format')!r} != 'oscairn.model-release'")
    if manifest.get('version') != 1:
        bad(f"manifest.version: {manifest.get('version')!r} != 1")
    if manifest.get('kind') != 'models':
        bad(f"manifest.kind: {manifest.get('kind')!r} != 'models'")
    check_object('package', manifest.get('package'), 'manifest.package', bad)
    tags = manifest.get('tags')
    if not isinstance(tags, list) or len(tags) > 16 or not all(isinstance(t, str) and re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9 ._-]{0,63}', t) for t in tags):
        bad('manifest.tags: invalid')
    mf = manifest.get('modelsFor')
    if not isinstance(mf, dict) or not isinstance(mf.get('id'), str) or not re.fullmatch(ID, mf['id']):
        bad('manifest.modelsFor: invalid')
    else:
        for k in mf:
            if k not in ('id', 'version'):
                bad(f'manifest.modelsFor: unknown field {k!r}')
        if 'version' in mf and (not isinstance(mf['version'], str) or not re.fullmatch(SEMVER, mf['version'])):
            bad(f"manifest.modelsFor.version: invalid {mf['version']!r}")
    lib = manifest.get('library')
    if not isinstance(lib, dict):
        bad('manifest.library: not an object')
    else:
        for k in ('file', 'sha256', 'size'):
            if k not in lib:
                bad(f'manifest.library: missing required {k!r}')
        for k in lib:
            if k not in ('file', 'sha256', 'size'):
                bad(f'manifest.library: unknown field {k!r}')
        if isinstance(lib.get('file'), str):
            if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,127}', lib['file']):
                bad(f"manifest.library.file: invalid {lib['file']!r}")
            lpath = os.path.join(dist, lib['file'])
            if not os.path.isfile(lpath):
                bad(f"manifest.library: {lib['file']} not in {dist}")
            else:
                if sha256(lpath) != lib.get('sha256'):
                    bad(f"manifest.library: {lib['file']}: sha256 mismatch")
                if os.path.getsize(lpath) != lib.get('size'):
                    bad(f"manifest.library: {lib['file']}: size mismatch")
                type_folder = c['TYPE_FOLDER'].strip('/') if c else 'Items/org.oscairn.va.model'
                prefix = type_folder + '/'
                try:
                    with zipfile.ZipFile(lpath) as z:
                        names = z.namelist()
                        if not names:
                            bad(f"manifest.library: {lib['file']} is empty")
                        if len(names) != len(set(names)) or len({n.lower() for n in names}) != len(names):
                            bad('manifest.library: duplicate or case-colliding entries')
                        items = set()
                        item_jsons = {}
                        for n in names:
                            if n.endswith('/'):
                                continue
                            parts = n.split('/')
                            if n.startswith('/') or '..' in parts or '\\' in n or any(s.startswith('.') for s in parts):
                                bad(f'manifest.library: unsafe entry {n!r}')
                                continue
                            if not n.startswith(prefix):
                                bad(f'manifest.library: {n!r} is not under {type_folder}/<Name>{MODEL_SUFFIX}/')
                                continue
                            rel_parts = n[len(prefix):].split('/')
                            if len(rel_parts) < 2 or not rel_parts[0].endswith(MODEL_SUFFIX) or len(rel_parts[0]) <= len(MODEL_SUFFIX):
                                bad(f'manifest.library: {n!r} is not under {type_folder}/<Name>{MODEL_SUFFIX}/')
                                continue
                            folder = f'{type_folder}/{rel_parts[0]}'
                            items.add(folder)
                            if len(rel_parts) == 2 and rel_parts[1].lower().endswith('.json'):
                                item_jsons.setdefault(folder, []).append(n)
                        if not items:
                            bad('manifest.library: holds no model items')
                        for folder in sorted(items):
                            doc_name = f'{folder}/{MODEL_DOC}'
                            if doc_name not in names:
                                bad(f'manifest.library: {folder} has no {MODEL_DOC}')
                                continue
                            if len(item_jsons.get(folder, [])) != 1:
                                bad(f'manifest.library: {folder} must contain exactly one JSON document, found {item_jsons.get(folder, [])!r}')
                                continue
                            err = check_model_bytes(z.read(doc_name), doc_name)
                            if err:
                                bad(f'manifest.library: {err}')
                except zipfile.BadZipFile as e:
                    bad(f"manifest.library: {lib['file']} is not a zip archive: {e}")
        else:
            bad('manifest.library.file: not a string')
        if not isinstance(lib.get('sha256'), str) or not re.fullmatch(r'[0-9a-f]{64}', lib['sha256']):
            bad('manifest.library.sha256: invalid')
        if not isinstance(lib.get('size'), int) or isinstance(lib.get('size'), bool) or not 1 <= lib['size'] <= 1992294400:
            bad('manifest.library.size: invalid')
    src = manifest.get('source')
    if not isinstance(src, dict):
        bad('manifest.source: not an object')
    else:
        for k in ('url', 'revision', 'tag'):
            if k not in src:
                bad(f'manifest.source: missing required {k!r}')
        for k in src:
            if k not in ('url', 'revision', 'tag'):
                bad(f'manifest.source: unknown field {k!r}')
        if not isinstance(src.get('url'), str) or not re.fullmatch(r'https://github\.com/oscairn/[A-Za-z0-9._-]+', src['url']):
            bad(f"manifest.source.url: invalid {src.get('url')!r}")
        if not isinstance(src.get('revision'), str) or not re.fullmatch(r'[0-9a-f]{40}', src['revision']):
            bad(f"manifest.source.revision: invalid {src.get('revision')!r}")
        tag_pat = (r'^' + re.escape(c['TAG_PREFIX']) + r'v[0-9]+\.[0-9]+\.[0-9]+$'
                   if c else r'^([A-Za-z0-9][A-Za-z0-9._-]{0,63}-)?v[0-9]+\.[0-9]+\.[0-9]+$')
        if not isinstance(src.get('tag'), str) or not re.fullmatch(tag_pat, src['tag']):
            bad(f"manifest.source.tag: {src.get('tag')!r} does not match {tag_pat}")
    if not isinstance(manifest.get('license'), str) or not re.fullmatch(r'[A-Za-z0-9.+() -]{1,256}', manifest['license']):
        bad(f"manifest.license: invalid {manifest.get('license')!r}")
    lfiles = manifest.get('licenseFiles')
    if not isinstance(lfiles, list) or not 1 <= len(lfiles) <= 64:
        bad('manifest.licenseFiles: not an array of 1..64 items')
    else:
        for i, row in enumerate(lfiles):
            check_object('licenseFiles', row, f'manifest.licenseFiles[{i}]', bad)
        check_files(dist, {'builds': [], 'licenseFiles': lfiles}, bad)


def main():
    args = sys.argv[1:]
    model_conf = None
    if len(args) >= 2 and args[0] == '--model':
        model_conf = args[1]
        args = args[2:]
    if len(args) not in (1, 2):
        sys.exit('usage: selfcheck.py [--model <conf>] <distdir> [manifest.json]')
    dist = args[0]
    path = args[1] if len(args) == 2 else os.path.join(dist, 'oscairn-release.json')
    with open(path, encoding='utf-8') as f:
        manifest = json.load(f)
    problems = []
    if model_conf is not None or manifest.get('kind') == 'models':
        check_model_manifest(dist, manifest, model_conf, problems.append)
    else:
        check_object('', manifest, 'manifest', problems.append)
        check_claims(manifest, problems.append)
        check_files(dist, manifest, problems.append)
        check_init(dist, manifest, problems.append)
        check_examples(dist, manifest, problems.append)
        check_layouts(dist, manifest, problems.append)
    if problems:
        for p in problems:
            print(f'selfcheck: {p}', file=sys.stderr)
        sys.exit(1)
    print(f'selfcheck: {path} passes')


if __name__ == '__main__':
    main()
