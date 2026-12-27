#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared plumbing for the release scripts: read release.conf / model conf, hash files, validate model JSONs."""
import hashlib
import json
import math
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, '..', '..'))

MODEL_FORMAT = 'org.oscairn.va.model'
MODEL_SUFFIX = '.ova-model'
MODEL_DOC = 'model.json'
MODEL_VERSION = 1
MAX_MODEL_BYTES = 1 << 20
MODEL_FIELDS = {
    'format', 'version', 'info',
    'osc_highpass_hz', 'output_invert', 'calibration_db', 'noise_gain',
    'drift_period_s', 'release_threshold', 'low_release_rate',
    'key_follow_semis', 'drift_mean_cents', 'drift_static_sd_cents',
    'drift_amp_cents', 'drift_cut_semis',
    'filter_drive_offset', 'filter_res_scale', 'filter_cutoff_offset_semis',
    'env_attack_scale', 'env_decay_scale',
    'chorus_mix', 'chorus_rate_hz', 'chorus_depth_ms', 'chorus_tone_hz',
}
MODEL_INFO_FIELDS = {
    'id', 'name', 'description', 'tags', 'color', 'revision', 'parent', 'hash', 'origin',
}
MODEL_SCALARS = {
    'osc_highpass_hz': (0.0, 500.0),
    'calibration_db': (-24.0, 12.0),
    'noise_gain': (0.0, 4.0),
    'drift_period_s': (0.1, 30.0),
    'release_threshold': (0.0, 1.0),
    'low_release_rate': (0.1, 2.0),
    'filter_drive_offset': (0.0, 80.0),
    'filter_res_scale': (0.25, 2.0),
    'filter_cutoff_offset_semis': (-24.0, 24.0),
    'env_attack_scale': (0.1, 4.0),
    'env_decay_scale': (0.1, 4.0),
    'chorus_mix': (0.0, 1.0),
    'chorus_rate_hz': (0.05, 10.0),
    'chorus_depth_ms': (0.0, 8.0),
    'chorus_tone_hz': (500.0, 20000.0),
}
MODEL_ARRAYS6 = {
    'key_follow_semis': (0.0, 4.0),
    'drift_mean_cents': (-100.0, 100.0),
    'drift_static_sd_cents': (0.0, 100.0),
    'drift_amp_cents': (0.0, 100.0),
    'drift_cut_semis': (0.0, 24.0),
}


def conf(path=None):
    """Parse a release conf's KEY=VALUE lines (the same file the sh scripts source)."""
    target = os.path.join(HERE, 'release.conf') if path is None else (
        path if os.path.isabs(path) else os.path.join(REPO, path))
    out = {}
    with open(target, encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            key, _, value = line.partition('=')
            out[key] = value.strip().strip('"')
    return out


def check_model_bytes(raw_bytes, label):
    """Validate an org.oscairn.va.model v1 JSON payload (RFC 0052). Returns error string or None."""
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
    if obj.get('format') != MODEL_FORMAT:
        return f'{label}: format is not {MODEL_FORMAT!r}'
    ver = obj.get('version')
    if not isinstance(ver, int) or isinstance(ver, bool) or ver != MODEL_VERSION:
        return f'{label}: version must be {MODEL_VERSION}'
    info = obj.get('info')
    if not isinstance(info, dict):
        return f'{label}: missing info object'
    for k in info:
        if k not in MODEL_INFO_FIELDS:
            return f'{label}: unknown field info.{k}'
    mid = info.get('id')
    if not isinstance(mid, str) or not 1 <= len(mid) <= 64 or not re.fullmatch(r'[A-Za-z0-9._-]+', mid):
        return f'{label}: invalid info.id {mid!r}'
    name = info.get('name')
    if not isinstance(name, str) or not 1 <= len(name) <= 256 or any(ord(c) < 0x20 or ord(c) == 0x7f for c in name):
        return f'{label}: invalid info.name {name!r}'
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
