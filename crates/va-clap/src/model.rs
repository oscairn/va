// SPDX-License-Identifier: AGPL-3.0-or-later
//! Library-item VA models (RFC 0052): type and format `org.oscairn.va.model`, version 1 (docs/models.md).
//!
//! A model is a `<Name>.ova-model` folder holding `model.json`: `format`, `version`, `info` and the laws it changes. A file is
//! untrusted input: every field's type, range and length is checked and an unknown one refused. A law the file leaves out is the
//! built-in Oscairn model's.
use crate::json::{self, Value};
use std::collections::BTreeMap;
use std::io::Read;
use std::path::{Path, PathBuf};
use va_core::sound::ModelParams;

pub const FORMAT: &str = "org.oscairn.va.model";
pub const VERSION: u32 = 1;
pub const BUILT_IN_ID: &str = "org.oscairn.va.oscairn";
const BUILT_IN_NAME: &str = "Oscairn";
const FOLDER_SUFFIX: &str = ".ova-model";
const DOCUMENT: &str = "model.json";
/// The most models an instance lists, the built-in one included.
pub const MAX_MODELS: usize = 64;
const MAX_FILE_BYTES: usize = 1 << 20;

#[derive(Clone, Debug, PartialEq)]
pub struct Model {
    pub id: String,
    pub name: String,
    /// 64 lowercase hex digits when the host gave them, else empty.
    pub sha256: String,
    pub params: ModelParams,
}

impl Model {
    /// The built-in model, always at index 0.
    pub fn built_in() -> Model {
        let (id, name) = (BUILT_IN_ID.into(), BUILT_IN_NAME.into());
        Model {
            id,
            name,
            sha256: String::new(),
            params: ModelParams::default(),
        }
    }
}

/// Whether a state's or a patch text's model token names the built-in model (its earlier names included).
pub fn is_built_in(token: &str) -> bool {
    let earlier = ["", "0", "oscairn", BUILT_IN_ID, "neutral", "org.oscairn.va.neutral"];
    earlier.iter().any(|name| name.eq_ignore_ascii_case(token))
}

/// The id an earlier name of a model stands for.
pub fn canonical_id(token: &str) -> &str {
    match token {
        t if is_built_in(t) => BUILT_IN_ID,
        "1" | "yamaha-an-x" => "org.oscairn.va.yamaha-an-x",
        t => t,
    }
}

pub fn is_sha256(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

/// The built-in model, then the valid model items in `folders`, sorted by id (hosts without `oscairn.assets/draft-5`). A refused item
/// and a second one of an id are left out, the reason added to `refused`.
pub fn list(folders: &[PathBuf], refused: &mut Vec<String>) -> Vec<Model> {
    let mut found: Vec<(Model, PathBuf)> = Vec::new();
    for folder in folders {
        let entries = std::fs::read_dir(folder)
            .into_iter()
            .flatten()
            .flatten()
            .map(|e| e.path());
        let is_item = |p: &PathBuf| {
            let name = p.file_name().and_then(|n| n.to_str());
            p.is_dir() && name.is_some_and(|n| n.len() > FOLDER_SUFFIX.len() && n.ends_with(FOLDER_SUFFIX))
        };
        let mut documents: Vec<PathBuf> = entries
            .filter(is_item)
            .map(|p| p.join(DOCUMENT))
            .filter(|p| p.is_file())
            .collect();
        documents.sort();
        for path in documents {
            match read(&path) {
                Ok(m) if is_built_in(&m.id) || found.iter().any(|(other, _)| other.id == m.id) => {
                    refused.push(format!(
                        "{}: id {} is already another model's; the first one is kept",
                        path.display(),
                        m.id
                    ))
                }
                Ok(m) => found.push((m, path)),
                Err(why) => refused.push(why),
            }
        }
    }
    found.sort_by(|(a, _), (b, _)| a.id.cmp(&b.id));
    if let Some((_, path)) = found.get(MAX_MODELS - 1) {
        refused.push(format!(
            "{}: more than {MAX_MODELS} models; this one and any after it are left out",
            path.display()
        ));
    }
    let found = found.into_iter().map(|(m, _)| m);
    std::iter::once(Model::built_in())
        .chain(found)
        .take(MAX_MODELS)
        .collect()
}

/// Reads and checks a model document. Refuses symlinks. The error names the path and what is wrong with it.
pub fn read(path: &Path) -> Result<Model, String> {
    let fail = |why: String| format!("{}: {why}", path.display());
    let meta = std::fs::symlink_metadata(path).map_err(|_| fail("cannot open file".into()))?;
    if meta.file_type().is_symlink() {
        return Err(fail("symlinks are not allowed".into()));
    }
    let mut text = Vec::new();
    std::fs::File::open(path)
        .and_then(|f| f.take(MAX_FILE_BYTES as u64 + 1).read_to_end(&mut text))
        .map_err(|_| fail("cannot open file".into()))?;
    if text.len() > MAX_FILE_BYTES {
        return Err(fail(format!("larger than {MAX_FILE_BYTES} bytes")));
    }
    let text = std::str::from_utf8(&text).map_err(|_| fail("not UTF-8".into()))?;
    parse(text).map_err(fail)
}

type Object = BTreeMap<String, Value>;

const INFO_FIELDS: [&str; 9] = [
    "id",
    "name",
    "description",
    "tags",
    "color",
    "revision",
    "parent",
    "hash",
    "origin",
];

/// Checks a model document's text.
pub fn parse(text: &str) -> Result<Model, String> {
    let root = json::parse(text).map_err(|e| format!("not valid JSON: {e}"))?;
    let root = root.as_object().ok_or("not a JSON object")?;
    let mut params = ModelParams::default();
    for (key, value) in root {
        let unknown = !matches!(key.as_str(), "format" | "version" | "info") && !law(&mut params, key, value)?;
        if unknown {
            return Err(format!("unknown field `{key}`"));
        }
    }
    match root.get("format") {
        None => return Err(format!("no `format`: a VA model says \"format\": \"{FORMAT}\"")),
        Some(f) if f.as_str() == Some(FORMAT) => {}
        Some(_) => return Err(format!("format is not \"{FORMAT}\": not a VA model")),
    }
    match root.get("version") {
        None => return Err("no `version`".into()),
        Some(v) if v.as_f64() == Some(VERSION.into()) => {}
        Some(_) => return Err(format!("version: this VA reads version {VERSION}")),
    }
    let info = root.get("info").and_then(Value::as_object).ok_or("no `info` object")?;
    if let Some(key) = info.keys().find(|k| !INFO_FIELDS.contains(&k.as_str())) {
        return Err(format!("unknown field `info.{key}`"));
    }
    let id = text_field(info, "id", 64)?;
    if !id
        .bytes()
        .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'.' | b'-' | b'_'))
    {
        return Err(format!(
            "`info.id` \"{id}\" has a character other than A-Z, a-z, 0-9, '.', '-' and '_'"
        ));
    }
    Ok(Model {
        id,
        name: text_field(info, "name", 256)?,
        sha256: String::new(),
        params,
    })
}

/// Sets the law a field gives, if it is one (else false).
fn law(m: &mut ModelParams, key: &str, value: &Value) -> Result<bool, String> {
    let one = |lo, hi| number(value, key, lo, hi);
    let six = |lo, hi| -> Result<[f32; 6], String> {
        let list = value.as_array().ok_or_else(|| format!("`{key}` is not an array"))?;
        if list.len() != 6 {
            return Err(format!("`{key}` has {} entries: it has 6", list.len()));
        }
        let mut six = [0.0; 6];
        for (i, (x, entry)) in six.iter_mut().zip(list).enumerate() {
            *x = number(entry, &format!("{key}[{i}]"), lo, hi)? as f32;
        }
        Ok(six)
    };
    match key {
        "osc_highpass_hz" => m.osc_highpass_hz = one(0.0, 500.0)? as f32,
        "output_invert" => match value {
            Value::Bool(b) => m.output_invert = *b,
            _ => return Err(format!("`{key}` is not true or false")),
        },
        "calibration_db" => m.calibration_db = one(-24.0, 12.0)?,
        "noise_gain" => m.noise_gain = one(0.0, 4.0)? as f32,
        "drift_period_s" => m.drift_period = one(0.1, 30.0)?,
        "release_threshold" => m.release_threshold = one(0.0, 1.0)?,
        "low_release_rate" => m.low_release_rate = one(0.1, 2.0)?,
        "key_follow_semis" => m.key_follow_semis = six(0.0, 4.0)?,
        "drift_mean_cents" => m.drift_mean = six(-100.0, 100.0)?,
        "drift_static_sd_cents" => m.drift_static_sd = six(0.0, 100.0)?,
        "drift_amp_cents" => m.drift_amp = six(0.0, 100.0)?,
        "drift_cut_semis" => m.drift_cut = six(0.0, 24.0)?,
        "filter_drive_offset" => m.filter_drive_offset = one(0.0, 80.0)? as f32,
        "filter_res_scale" => m.filter_res_scale = one(0.25, 2.0)? as f32,
        "filter_cutoff_offset_semis" => m.filter_cutoff_offset_semis = one(-24.0, 24.0)? as f32,
        "env_attack_scale" => m.env_attack_scale = one(0.1, 4.0)?,
        "env_decay_scale" => m.env_decay_scale = one(0.1, 4.0)?,
        "chorus_mix" => m.chorus_mix = one(0.0, 1.0)? as f32,
        "chorus_rate_hz" => m.chorus_rate_hz = one(0.05, 10.0)? as f32,
        "chorus_depth_ms" => m.chorus_depth_ms = one(0.0, 8.0)? as f32,
        "chorus_tone_hz" => m.chorus_tone_hz = one(500.0, 20000.0)? as f32,
        _ => return Ok(false),
    }
    Ok(true)
}

fn number(value: &Value, at: &str, lo: f64, hi: f64) -> Result<f64, String> {
    match value.as_f64() {
        None => Err(format!("`{at}` is not a number")),
        Some(x) if (lo..=hi).contains(&x) => Ok(x),
        Some(x) => Err(format!("`{at}` is {x}: {lo} to {hi}")),
    }
}

/// A required text of `info`: 1 to `max` bytes, no control character.
fn text_field(info: &Object, key: &str, max: usize) -> Result<String, String> {
    let s = info.get(key).ok_or_else(|| format!("no `{key}`"))?;
    let s = s.as_str().ok_or_else(|| format!("`{key}` is not a string"))?;
    if s.is_empty() || s.len() > max {
        return Err(format!("`{key}` is {} bytes: 1 to {max}", s.len()));
    }
    if s.bytes().any(|c| c < 0x20 || c == 0x7f) {
        return Err(format!("`{key}` has a control character"));
    }
    Ok(s.into())
}
