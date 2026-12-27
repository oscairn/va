// SPDX-License-Identifier: AGPL-3.0-or-later
//! docs/parameters.md and docs/models.md agree with the code, and the shipped layout and models are ones the plugin takes.
//!
//! Not checked: the rest of the parameters' "Unit / value labels" and "What it does" columns, the law tables' measured ranges, and
//! the raw parameters' ranges and defaults (free text in the docs; core/params.inc is the source of every raw range and default).
use std::collections::BTreeSet;
use std::path::{Path, PathBuf};
use va_clap::model;
use va_clap::params::{COUNT, KNOBS, PARAMS};
use va_core::params::PARAM_DEFS;

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")
}
/// (line ends as in the repository, however git checked it out)
fn read(path: &str) -> String {
    let text = std::fs::read_to_string(root().join(path)).unwrap_or_else(|e| panic!("{path}: {e}"));
    text.replace("\r\n", "\n")
}

/// The cells of every table row of `path` with exactly `count` cells, without backticks.
fn rows(path: &str, count: usize) -> Vec<Vec<String>> {
    let cells = |line: &str| {
        let inner = line.trim().strip_prefix('|')?.strip_suffix('|')?;
        Some(
            inner
                .split('|')
                .map(|c| c.replace('`', "").trim().to_owned())
                .collect::<Vec<_>>(),
        )
    };
    read(path)
        .lines()
        .filter_map(cells)
        .filter(|r| r.len() == count)
        .collect()
}

/// A plain number or a fraction (a/b).
fn number(text: &str) -> Option<f64> {
    match text.split_once('/') {
        Some((a, b)) => Some(a.parse::<f64>().ok()? / b.parse::<f64>().ok()?),
        None => text.parse().ok(),
    }
}

#[test]
fn parameters_md_has_every_parameter_as_it_is() {
    let is_id = |r: &Vec<String>| !r[0].is_empty() && r[0].bytes().all(|b| b.is_ascii_digit());
    let rows: Vec<_> = rows("docs/parameters.md", 11).into_iter().filter(is_id).collect();
    assert_eq!(rows.len(), COUNT);
    for (i, (c, p)) in rows.iter().zip(&PARAMS).enumerate() {
        let at = format!("parameter {i} ({})", p.name);
        let expected = [
            i.to_string(),
            p.name.into(),
            if p.key.is_empty() { "none" } else { p.key }.into(),
            p.min.to_string(),
            p.max.to_string(),
        ];
        assert_eq!(c[..5], expected, "{at}");
        assert_eq!(number(&c[5]), Some(p.def), "{at}: default");
        assert_eq!(c[6], if p.stepped { "yes" } else { "no" }, "{at}: stepped");
        if let Some(raw) = p.raw {
            assert!(
                c[7].contains(PARAM_DEFS[raw].id),
                "{at}: the unit column does not name {}",
                PARAM_DEFS[raw].id
            );
        }
        assert_eq!(c[8], "none", "{at}: module");
        assert_eq!(c[9], "No", "{at}: no model sets a default");
        let count = |x| c[10].matches(x).count();
        let whole = c[10].ends_with('.') && count('(') == count(')') && count('[') == count(']');
        assert!(whole, "{at}: what it does is not a whole sentence: {}", c[10]);
    }
}

/// The law tables of data/laws.rs (`static NAME: Law`) and data/filters.rs (`static NAME: [f32; N]`; X and Y grids are one table).
fn law_names() -> BTreeSet<String> {
    let statics = |file: &str, kind: &str| -> Vec<String> {
        let source = read(&format!("crates/va-core/src/data/{file}.rs"));
        let name = |line: &str| {
            let (name, of) = line.split_once("static ")?.1.split_once(": ")?;
            of.starts_with(kind).then(|| name.to_owned())
        };
        source.lines().filter_map(name).collect()
    };
    let grid = |name: String| name.trim_end_matches("_X").trim_end_matches("_Y").to_owned();
    let laws = statics("laws", "Law ").into_iter();
    laws.chain(statics("filters", "[f32;").into_iter().map(grid)).collect()
}

#[test]
fn models_md_lists_every_law_table_and_counts_the_raw_parameters() {
    let rows = rows("docs/models.md", 6);
    let documented: BTreeSet<_> = rows
        .iter()
        .filter(|r| r[1].starts_with("crates/va-core/src/data/"))
        .map(|r| r[0].clone())
        .collect();
    assert_eq!(documented, law_names());

    let raw = read("core/params.inc").lines().filter(|l| l.starts_with("X(")).count();
    assert_eq!(raw, PARAM_DEFS.len());
    let row = rows
        .iter()
        .find(|r| r[0] == "core/params.inc")
        .expect("a row for core/params.inc");
    assert_eq!(row[1], raw.to_string());
    let text = read("docs/models.md").split_whitespace().collect::<Vec<_>>().join(" ");
    let destinations = PARAMS.iter().filter(|p| p.raw.is_some()).count();
    let shown = destinations + KNOBS;
    for claim in [
        format!("The shell exposes {destinations} "),
        format!("CLAP parameters show {shown} "),
        format!("the other {} ", raw - shown),
    ] {
        assert!(text.contains(&claim), "docs/models.md does not say \"{claim}\"");
    }
}

#[test]
fn the_layout_names_real_parameters() {
    for path in ["Layouts/va.json", "Layouts/va-compact.json"] {
        let text = read(path);
        let count = |needle: &str| text.matches(needle).count();
        assert_eq!(count(r#""format": "oscairn.layout""#), 1, "{path}");
        assert_eq!(count(r#""version": 2"#), 1, "{path}");
        assert_eq!(count(r#""element": "item-picker""#), 1, "{path}");
        assert_eq!(count(r#""title": ""#), 8, "{path} pages");
        assert!(text.contains(r#""type": "org.oscairn.va.model""#), "{path}");
        let mut ids = 0;
        let mut rest = text.as_str();
        while let Some(pos) = rest.find(r#""id": "#) {
            rest = &rest[pos + 6..];
            if !rest.starts_with('"') {
                let end = rest.find(|c: char| !c.is_ascii_digit()).unwrap_or(rest.len());
                let id: usize = rest[..end].parse().expect(path);
                assert!(id < COUNT, "{path} names parameter {id}");
                ids += 1;
            }
        }
        assert!(ids > 0, "{path}");
        let mut rest = text.as_str();
        while let Some(pos) = rest.find(r#""source": ""#) {
            rest = &rest[pos + 11..];
            let end = rest.find('"').expect(path);
            let src = &rest[..end];
            let full = root().join("Layouts").join(src);
            let bytes = std::fs::metadata(&full)
                .unwrap_or_else(|e| panic!("{full:?}: {e}"))
                .len();
            assert!(bytes <= 16_384, "{src} is {bytes} bytes (> 16384)");
        }
    }
}

#[test]
fn shipped_models_load_and_bad_ones_are_refused() {
    let of_type = read("Types/org.oscairn.va/model.json");
    for text in ["org.oscairn.va.model", ".ova-model", "Items/org.oscairn.va.model"] {
        assert!(
            of_type.contains(&format!("\"{text}\"")),
            "Types/org.oscairn.va/model.json: {text}"
        );
    }
    assert!(read("docs/model.schema.json").contains("\"org.oscairn.va.model\""));

    let mut refused = Vec::new();
    let models = model::list(
        &[root().join("Models-Yamaha"), root().join("Models-Roland")],
        &mut refused,
    );
    assert_eq!(refused, [""; 0]);
    assert_eq!(models[0], model::Model::built_in());
    let yamaha = models
        .iter()
        .find(|m| m.id == "org.oscairn.va.yamaha-an-x")
        .expect("Yamaha AN-X");
    assert_eq!(yamaha.name, "Yamaha AN-X");
    assert!(yamaha.params.osc_highpass_hz == 17.0 && yamaha.params.output_invert);
    for (id, name, has_chorus) in [
        ("org.oscairn.va.roland-juno-106", "Roland JUNO-106", true),
        ("org.oscairn.va.roland-jupiter-8", "Roland JUPITER-8", false),
        ("org.oscairn.va.roland-jx-8p", "Roland JX-8P", true),
        ("org.oscairn.va.roland-sh-101", "Roland SH-101", false),
    ] {
        let m = models.iter().find(|m| m.id == id).unwrap_or_else(|| panic!("{id}"));
        assert_eq!(m.name, name);
        assert_eq!(m.params.chorus_mix > 0.0, has_chorus, "{id} chorus_mix");
        assert!(m.params.filter_drive_offset > 0.0, "{id} filter_drive_offset");
    }

    let file = |version: u32, info: &str, more: &str| {
        format!(r#"{{"format":"org.oscairn.va.model","version":{version},"info":{info}{more}}}"#)
    };
    let info = r#"{"id":"x.y","name":"X"}"#;
    let minimal = model::parse(&file(1, info, "")).expect("a minimal model");
    assert_eq!(minimal.params, model::Model::built_in().params);
    for bad in [
        "[]".into(),
        "{".into(),
        file(1, info, "").replace(".va.model", ".organ.voicing"),
        file(2, info, ""),
        file(1, r#"{"id":"x/y","name":"X"}"#, ""),
        file(1, info, r#","unknown_field":1"#),
        file(1, info, r#","osc_highpass_hz":501"#),
        file(1, info, r#","osc_highpass_hz":-1"#),
        file(1, info, r#","output_invert":1"#),
        file(1, info, r#","calibration_db":99"#),
        file(1, info, r#","key_follow_semis":[0,1,2]"#),
        file(1, info, r#","filter_drive_offset":81"#),
        file(1, info, r#","filter_res_scale":0.1"#),
        file(1, info, r#","filter_cutoff_offset_semis":25"#),
        file(1, info, r#","env_attack_scale":0.05"#),
        file(1, info, r#","env_decay_scale":5.0"#),
        file(1, info, r#","chorus_mix":1.5"#),
        file(1, info, r#","chorus_rate_hz":0.01"#),
        file(1, info, r#","chorus_depth_ms":9.0"#),
        file(1, info, r#","chorus_tone_hz":100"#),
    ] {
        assert!(model::parse(&bad).is_err(), "taken: {bad}");
    }
}

/// What tools/release/selfcheck.py asks of it at a release: 1 to 1000 bytes of printable text.
#[test]
fn the_sound_changes_fit_the_manifest() {
    let conf = read("tools/release/release.conf");
    let line = conf.lines().find_map(|l| l.strip_prefix("SOUND_CHANGES=\"")).unwrap();
    let text = line.strip_suffix('"').unwrap();
    assert!((1..=1000).contains(&text.len()), "{} bytes", text.len());
    assert!(text.bytes().all(|b| matches!(b, b' '..=b'~')));
}
