#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared plumbing for the release scripts: read release.conf, hash files, validate model JSONs."""
import hashlib
import json
import math
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, '..', '..'))

MODEL_KIND = 'org.oscairn.va/model'
MODEL_VERSION = 1
MAX_MODEL_BYTES = 1 << 20
MODEL_FIELDS = {
    'kind', 'version', 'id', 'name', 'notes',
    'osc_highpass_hz', 'output_invert', 'calibration_db', 'noise_gain',
    'drift_period_s', 'release_threshold', 'low_release_rate',
    'key_follow_semis', 'drift_mean_cents', 'drift_static_sd_cents',
    'drift_amp_cents', 'drift_cut_semis',
}
MODEL_SCALARS = {
    'osc_highpass_hz': (0.0, 500.0),
    'calibration_db': (-24.0, 12.0),
    'noise_gain': (0.0, 4.0),
    'drift_period_s': (0.1, 30.0),
    'release_threshold': (0.0, 1.0),
    'low_release_rate': (0.1, 2.0),
}
MODEL_ARRAYS6 = {
    'key_follow_semis': (0.0, 4.0),
    'drift_mean_cents': (-100.0, 100.0),
    'drift_static_sd_cents': (0.0, 100.0),
    'drift_amp_cents': (0.0, 100.0),
    'drift_cut_semis': (0.0, 24.0),
}


def conf():
    """Parse release.conf's KEY=VALUE lines (the same file the sh scripts source)."""
    out = {}
    with open(os.path.join(HERE, 'release.conf'), encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            key, _, value = line.partition('=')
            out[key] = value.strip().strip('"')
    return out


def asset_parts(c=None):
    """Parse ASSET_PARTS: semicolon-separated '<id> <version> <folder> [name]' entries."""
    c = conf() if c is None else c
    raw = c.get('ASSET_PARTS', '').strip()
    if not raw:
        return []
    out = []
    for entry in raw.split(';'):
        entry = entry.strip()
        if not entry:
            continue
        parts = entry.split(None, 3)
        if len(parts) < 3:
            raise SystemExit(f'release_conf: ASSET_PARTS entry {entry!r} must be "<id> <version> <folder> [name]"')
        asset_id, version, folder = parts[0], parts[1], parts[2]
        name = parts[3] if len(parts) == 4 else f"{c['PACKAGE_NAME']} {folder.lower()}"
        out.append({'id': asset_id, 'version': version, 'folder': folder, 'name': name,
                    'file': f'{asset_id}-{version}.zip'})
    return out


def check_model_bytes(raw_bytes, label):
    """Validate an org.oscairn.va/model v1 JSON payload. Returns error string or None."""
    if len(raw_bytes) > MAX_MODEL_BYTES:
        return f'{label}: larger than {MAX_MODEL_BYTES} bytes'
    try:
        obj = json.loads(raw_bytes.decode('utf-8'))
    except Exception as e:
        return f'{label}: not valid JSON: {e}'
    if not isinstance(obj, dict):
        return f'{label}: not a JSON object'
    for k in obj:
        if k not in MODEL_FIELDS:
            return f'{label}: unknown field {k!r}'
    if obj.get('kind') != MODEL_KIND:
        return f'{label}: kind is not {MODEL_KIND!r}'
    ver = obj.get('version')
    if not isinstance(ver, int) or isinstance(ver, bool) or ver != MODEL_VERSION:
        return f'{label}: version must be {MODEL_VERSION}'
    mid = obj.get('id')
    if not isinstance(mid, str) or not 1 <= len(mid) <= 128 or not re.fullmatch(r'[A-Za-z0-9._-]+', mid):
        return f'{label}: invalid id {mid!r}'
    name = obj.get('name')
    if not isinstance(name, str) or not 1 <= len(name) <= 64 or any(ord(c) < 0x20 or ord(c) == 0x7f for c in name):
        return f'{label}: invalid name {name!r}'
    if 'notes' in obj:
        notes = obj['notes']
        if not isinstance(notes, str) or not 1 <= len(notes) <= 4096:
            return f'{label}: invalid notes'
    if 'output_invert' in obj and not isinstance(obj['output_invert'], bool):
        return f'{label}: output_invert must be boolean'
    for k, (lo, hi) in MODEL_SCALARS.items():
        if k in obj:
            v = obj[k]
            if not isinstance(v, (int, float)) or isinstance(v, bool) or not math.isfinite(v) or not lo <= v <= hi:
                return f'{label}: {k} is {v!r}: {lo} to {hi}'
    for k, (lo, hi) in MODEL_ARRAYS6.items():
        if k in obj:
            arr = obj[k]
            if not isinstance(arr, list) or len(arr) != 6:
                return f'{label}: {k} must be an array of 6 numbers'
            for i, v in enumerate(arr):
                if not isinstance(v, (int, float)) or isinstance(v, bool) or not math.isfinite(v) or not lo <= v <= hi:
                    return f'{label}: {k}[{i}] is {v!r}: {lo} to {hi}'
    return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()
