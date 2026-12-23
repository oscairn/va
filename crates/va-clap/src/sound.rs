// SPDX-License-Identifier: AGPL-3.0-or-later
//! One sound's values as the shell holds, saves and loads them: its parameters, the reference's raw parameters and its model; and
//! its text forms (docs/design.md, "State"). Main thread.
use crate::model::{self, Model};
use crate::params::*;
use std::io::Write;
use va_core::params::id as raw;
use va_core::patch::Patch;
use va_core::sound::ModelParams;

#[derive(Clone)]
pub struct Sound {
    pub values: [f32; COUNT],
    pub raw: Patch,
    /// None: the built-in model.
    pub model: Option<Chosen>,
}
/// A model as a sound keeps it.
#[derive(Clone)]
pub struct Chosen {
    pub id: String,
    pub sha256: String,
    pub params: ModelParams,
}

impl Default for Sound {
    fn default() -> Sound {
        let values = core::array::from_fn(|i| PARAMS[i].def as f32);
        Sound {
            values,
            raw: Patch::default(),
            model: None,
        }
    }
}

/// The largest value of a parameter with `models` models listed.
pub fn max(id: usize, models: usize) -> f64 {
    if id == MODEL {
        (models - 1) as f64
    } else {
        PARAMS[id].max
    }
}
pub fn valid(id: usize, x: f64, models: usize) -> bool {
    (PARAMS[id].min..=max(id, models)).contains(&x)
}
/// A finite value held within the parameter's range (a stepped one's rounded). Any thread; the model's is its own.
pub fn clamp(id: usize, x: f64) -> f32 {
    let p = &PARAMS[id];
    let x = x.max(p.min).min(p.max);
    (if p.stepped { x.round() } else { x }) as f32
}

fn knob_raw(k: usize) -> usize {
    raw::PartAssignableKnob1Value + k
}

impl Sound {
    /// The raw patch with the knobs and destinations as the parameters have them.
    pub fn current_raw(&self) -> Patch {
        let mut q = self.raw.clone();
        for (k, x) in self.values[KNOB1..][..KNOBS].iter().enumerate() {
            q.set(knob_raw(k), (x * 1023.0).round() as i32);
        }
        for (p, x) in PARAMS.iter().zip(&self.values) {
            if let Some(raw) = p.raw {
                q.set(raw, x.round() as i32 + p.raw_zero);
            }
        }
        q
    }
    /// Takes a raw patch: the destinations and the part's offsets are its values (those it has none for are at 0).
    fn set_raw(&mut self, raw: Patch) {
        for (p, x) in PARAMS
            .iter()
            .zip(&mut self.values)
            .filter(|(p, _)| p.dest.is_some() || p.raw.is_some())
        {
            *x = p.raw.map_or(0.0, |r| (raw.get(r) - p.raw_zero) as f32);
        }
        self.raw = raw;
        self.raw = self.current_raw();
    }
    pub fn set_model(&mut self, models: &[Model], index: usize, sha256: &str) {
        let m = models.get(index).filter(|_| index > 0);
        self.values[MODEL] = if m.is_some() { index as f32 } else { 0.0 };
        self.model = m.map(|m| Chosen {
            id: m.id.clone(),
            sha256: if m.sha256.is_empty() {
                sha256.into()
            } else {
                m.sha256.clone()
            },
            params: m.params,
        });
    }
    pub fn model_params(&self) -> ModelParams {
        self.model.as_ref().map_or_else(ModelParams::default, |m| m.params)
    }

    // ---- state ----------------------------------------------------------------------------------

    /// Its values, its raw parameters as one quoted text, its output bus and, unless it is the built-in one, its model; each after a
    /// space, numbers with `digits` significant digits.
    pub fn write(&self, out: &mut Vec<u8>, digits: usize) {
        for x in &self.values[..STATE_COUNT] {
            let _ = write!(out, " {}", general((*x).into(), digits));
        }
        // (a raw text has nothing to escape)
        let _ = write!(
            out,
            " \"{}\" {}",
            self.current_raw(),
            general(self.values[BUS].into(), digits)
        );
        if let Some(m) = &self.model {
            let _ = write!(out, " {}", m.id);
            if !m.sha256.is_empty() {
                let _ = write!(out, " {}", m.sha256);
            }
        }
    }
    /// Reads what [`Sound::write`] wrote; `bus`: false for a state 4, which ends before it. A model that is not installed is the
    /// built-in one's, its id given to `missing`.
    pub fn read(text: &mut Reader, bus: bool, models: &[Model], missing: &mut dyn FnMut(&str)) -> Option<Sound> {
        let mut s = Sound::default();
        for id in 0..STATE_COUNT {
            s.values[id] = clamp(id, text.number().filter(|&x| valid(id, x, models.len()))?);
        }
        let raw = Patch::parse(std::str::from_utf8(&text.quoted()?).ok()?).ok()?;
        if bus {
            s.values[BUS] = clamp(BUS, text.number().filter(|&x| valid(BUS, x, models.len()))?);
            if !text.at_line_end() {
                let token = std::str::from_utf8(text.token()?).ok()?;
                let sha256 = if text.at_line_end() {
                    ""
                } else {
                    std::str::from_utf8(text.token()?).ok()?
                };
                let index = find_model(models, token, sha256);
                if index.is_none() {
                    missing(model::canonical_id(token));
                }
                s.set_model(models, index.unwrap_or(0), sha256);
            }
        }
        s.set_raw(raw);
        Some(s)
    }

    /// Reads a patch text (`prepare`): whitespace-separated name=value pairs, the shell's own and the sound's raw parameters by their ids
    /// (core/params.inc; an optional leading "vcore-patch/1"). What it does not name is at its default.
    pub fn parse(text: &str, models: &[Model]) -> Result<Sound, String> {
        let mut s = Sound::default();
        let mut raw_text = String::from("vcore-patch/1");
        let mut given = [false; COUNT];
        for token in text.split_ascii_whitespace().filter(|&t| t != "vcore-patch/1") {
            let malformed = || format!("line 1: unknown or malformed '{token}'");
            let (key, value) = token.split_once('=').ok_or_else(malformed)?;
            let Some(id) = PARAMS.iter().position(|p| !p.key.is_empty() && p.key == key) else {
                va_core::params::find(key).ok_or_else(malformed)?;
                raw_text = raw_text + " " + token;
                continue;
            };
            let number = value.parse().ok().filter(|&x| valid(id, x, models.len()));
            given[id] = true;
            if id == MODEL {
                let index = find_model(models, value, "").or(number.map(|x| x.round() as usize));
                let index = index.ok_or_else(|| format!("line 1: unknown model in '{token}'"))?;
                s.set_model(models, index, "");
            } else {
                s.values[id] = clamp(id, number.ok_or_else(|| format!("line 1: bad value in '{token}'"))?);
            }
        }
        let raw = Patch::parse(&raw_text).map_err(|e| format!("line 1: {e}"))?;
        for k in (0..KNOBS).filter(|k| !given[KNOB1 + k]) {
            // a knob not named starts at the patch's own value
            s.values[KNOB1 + k] = raw.get(knob_raw(k)) as f32 / 1023.0;
        }
        s.set_raw(raw);
        Ok(s)
    }
}

/// The index of the model a token names: by its id and hash, by its hash, then by its id.
pub fn find_model(models: &[Model], token: &str, sha256: &str) -> Option<usize> {
    let id = model::canonical_id(token);
    if id == model::BUILT_IN_ID {
        return Some(0);
    }
    let find = |is: &dyn Fn(&Model) -> bool| models.iter().skip(1).position(is).map(|i| i + 1);
    let by_hash = || find(&|m| m.id == id && m.sha256 == sha256).or_else(|| find(&|m| m.sha256 == sha256));
    let hashed = if sha256.is_empty() { None } else { by_hash() };
    hashed.or_else(|| find(&|m| m.id == id))
}

/// A number as C's `%.<digits>g`: the form every saved state has.
pub fn general(x: f64, digits: usize) -> String {
    let scientific = format!("{x:.*e}", digits - 1);
    let Some((mantissa, exponent)) = scientific.split_once('e') else {
        return scientific;
    };
    let e: i32 = exponent.parse().unwrap_or(0);
    let trim = |s: &str| {
        if s.contains('.') {
            s.trim_end_matches('0').trim_end_matches('.').into()
        } else {
            String::from(s)
        }
    };
    if e < -4 || e >= digits as i32 {
        format!("{}e{}{:02}", trim(mantissa), if e < 0 { '-' } else { '+' }, e.abs())
    } else {
        trim(&format!("{x:.*}", (digits as i32 - 1 - e) as usize))
    }
}

/// Appends a quoted text: `"` and `\` escaped.
pub fn quote(out: &mut Vec<u8>, text: &[u8]) {
    out.push(b'"');
    for &c in text {
        if matches!(c, b'"' | b'\\') {
            out.push(b'\\');
        }
        out.push(c);
    }
    out.push(b'"');
}

/// The words of a saved text.
pub struct Reader<'a>(pub &'a [u8]);
impl<'a> Reader<'a> {
    fn skip_space(&mut self) {
        self.0 = self.0.trim_ascii_start();
    }
    pub fn token(&mut self) -> Option<&'a [u8]> {
        self.skip_space();
        let end = self.0.iter().position(u8::is_ascii_whitespace).unwrap_or(self.0.len());
        let (token, rest) = self.0.split_at(end);
        self.0 = rest;
        (!token.is_empty()).then_some(token)
    }
    pub fn number(&mut self) -> Option<f64> {
        std::str::from_utf8(self.token()?).ok()?.parse().ok()
    }
    /// A [`quote`]d text, or a plain word.
    pub fn quoted(&mut self) -> Option<Vec<u8>> {
        self.skip_space();
        let Some(rest) = self.0.strip_prefix(b"\"") else {
            return self.token().map(<[u8]>::to_vec);
        };
        let mut text = Vec::new();
        let mut bytes = rest.iter();
        loop {
            match bytes.next()? {
                b'"' => break,
                b'\\' => text.push(*bytes.next()?),
                &c => text.push(c),
            }
        }
        self.0 = bytes.as_slice();
        Some(text)
    }
    /// Whether nothing is left on this line.
    pub fn at_line_end(&mut self) -> bool {
        while let Some(rest) = self.0.strip_prefix(b" ") {
            self.0 = rest;
        }
        matches!(self.0.first(), None | Some(b'\n' | b'\r'))
    }
    pub fn at_end(&mut self) -> bool {
        self.skip_space();
        self.0.is_empty()
    }
    /// The rest of the line, its end taken.
    pub fn line(&mut self) -> &'a [u8] {
        let end = self.0.iter().position(|&c| c == b'\n');
        let line = &self.0[..end.unwrap_or(self.0.len())];
        self.0 = &self.0[end.map_or(self.0.len(), |e| e + 1)..];
        line
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn numbers_as_c_writes_them() {
        for (x, digits, text) in [
            (0.0, 9, "0"),
            (1.0, 9, "1"),
            (f64::from(0.500_488_76_f32), 9, "0.500488758"),
            (f64::from(0.1_f32), 17, "0.10000000149011612"),
            (64.0, 9, "64"),
            (-0.25, 17, "-0.25"),
            (1.0e-5, 9, "1e-05"),
            (0.0001, 9, "0.0001"),
            (1.0e9, 9, "1e+09"),
            (999_999_999.9, 9, "1e+09"),
        ] {
            assert_eq!(general(x, digits), text);
        }
    }

    #[test]
    fn a_sound_comes_back_from_its_text() {
        let sound = Sound::parse(
            "level=0.25 bus=3 knob2=0.1 Filter1FilterCutoff=700",
            &[Model::built_in()],
        )
        .unwrap();
        for digits in [9, 17] {
            let mut text = Vec::new();
            sound.write(&mut text, digits);
            let back = Sound::read(&mut Reader(&text), true, &[Model::built_in()], &mut |_| panic!()).unwrap();
            assert!(back.values == sound.values && back.raw == sound.raw && back.model.is_none());
        }
    }

    #[test]
    fn quoted_texts() {
        let mut out = Vec::new();
        quote(&mut out, br#"a "b" \c"#);
        out.extend(b" next");
        let mut r = Reader(&out);
        assert_eq!(r.quoted().unwrap(), br#"a "b" \c"#);
        assert_eq!(r.token().unwrap(), b"next");
        assert!(r.at_end() && Reader(b"\"open").quoted().is_none());
    }
}
