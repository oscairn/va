// SPDX-License-Identifier: AGPL-3.0-or-later
//! Writes the raw parameters (`core/params.inc`, one `X(Id, "name", min, max, default)` a line; other
//! tools read that file too) as Rust: `PARAM_COUNT`, `PARAM_DEFS` and one constant per id.
use std::fmt::Write;
use std::path::PathBuf;

fn main() {
    let source = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap()).join("../../core/params.inc");
    println!("cargo:rerun-if-changed={}", source.display());
    let text = std::fs::read_to_string(&source).unwrap_or_else(|e| panic!("{}: {e}", source.display()));
    let (mut defs, mut ids, mut n) = (String::new(), String::new(), 0);
    for line in text.lines().filter(|l| !l.starts_with("//") && !l.trim().is_empty()) {
        let row = line.strip_prefix("X(").and_then(|l| l.strip_suffix(')'));
        let (id, rest) = row.and_then(|r| r.split_once(", \"")).expect(line);
        let (name, range) = rest.split_once("\", ").expect(line);
        let r: Vec<i16> = range.split(", ").map(|x| x.parse().expect(line)).collect();
        let [lo, hi, def] = r[..] else { panic!("{line}") };
        writeln!(
            defs,
            "    ParamDef {{ id: {id:?}, name: {name:?}, lo: {lo}, hi: {hi}, def: {def} }},"
        )
        .unwrap();
        writeln!(ids, "pub const {id}: usize = {n};").unwrap();
        n += 1;
    }
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap());
    let defs =
        format!("pub const PARAM_COUNT: usize = {n};\npub static PARAM_DEFS: [ParamDef; PARAM_COUNT] = [\n{defs}];\n");
    std::fs::write(out.join("param_defs.rs"), defs).unwrap();
    std::fs::write(out.join("param_ids.rs"), ids).unwrap();
}
