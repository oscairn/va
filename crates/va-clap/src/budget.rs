// SPDX-License-Identifier: AGPL-3.0-or-later
//! `oscairn.voice-budget` (draft 2, RFC 0018 and RFC 0046) for a plugin's own pool of notes: the settings the host gives ([`Limits`]),
//! the order to give notes up in ([`victim`]) and the report of each sound's least important ones ([`Importance`]). The rules are the
//! platform's own helper's (`voice-budget-plugin.hpp`), the same in every plugin. Audio thread: no allocation.
use oscairn_clap_sys::{
    oscairn_voice_budget_context, oscairn_voice_budget_importance, oscairn_voice_budget_least,
    OSCAIRN_VOICE_BUDGET_LEAST, OSCAIRN_VOICE_BUDGET_LEGATO, OSCAIRN_VOICE_BUDGET_MAX_CONTEXTS,
    OSCAIRN_VOICE_BUDGET_MONO, OSCAIRN_VOICE_BUDGET_SELECTED, OSCAIRN_VOICE_BUDGET_STRUCK,
};
use std::cmp::Ordering;

const CONTEXTS: usize = OSCAIRN_VOICE_BUDGET_MAX_CONTEXTS as usize;
const LEAST: usize = OSCAIRN_VOICE_BUDGET_LEAST as usize;

/// A note struck this recently (ms) is not judged by its level, and goes last in its tier.
const STRUCK_MS: f64 = 50.0;
/// Below this at the plugin's output a note counts as released.
const INAUDIBLE_DB: f32 = -60.0;
/// A note counts this much quieter for each second of its age, up to so many.
const AGED_DB_PER_SECOND: f64 = 1.0;
const AGED_SECONDS_MOST: f64 = 10.0;

/// The host's settings, as `set_limits` last gave them.
#[derive(Default)]
pub struct Limits {
    /// Notes for the instance; 0: as many as the pool holds.
    pub limit: u32,
    contexts: [oscairn_voice_budget_context; CONTEXTS],
    count: usize,
}
impl Limits {
    pub fn set(&mut self, limit: u32, contexts: &[oscairn_voice_budget_context]) {
        self.limit = limit;
        self.count = contexts.len().min(CONTEXTS);
        self.contexts[..self.count].copy_from_slice(&contexts[..self.count]);
    }
    /// A sound's settings: its own entry; else, for one a channel selects, the entry for the selected sounds; else none.
    pub fn of(&self, id: u32, selected: bool) -> oscairn_voice_budget_context {
        let entry = |id| self.contexts[..self.count].iter().find(|c| c.context == id).copied();
        let own = if id == OSCAIRN_VOICE_BUDGET_SELECTED {
            None
        } else {
            entry(id)
        };
        own.or_else(|| {
            if selected {
                entry(OSCAIRN_VOICE_BUDGET_SELECTED)
            } else {
                None
            }
        })
        .unwrap_or(oscairn_voice_budget_context {
            context: id,
            ..Default::default()
        })
    }
}

fn level_db(gain: f64) -> f32 {
    if gain > 1e-6 {
        (20.0 * gain.log10()).clamp(-120.0, 24.0) as f32
    } else {
        -120.0
    }
}

/// A note as the order sees it.
#[derive(Clone, Copy, Default)]
pub struct Candidate {
    /// Its sound's id, and whether a channel selects it.
    pub context: u32,
    pub selected: bool,
    /// Its key is down; or its key is up and a pedal holds it.
    pub held: bool,
    pub pedaled: bool,
    /// Already fading out: giving it up frees nothing new.
    pub ending: bool,
    /// The sound itself plays mono, whatever the host says.
    pub mono: bool,
    /// Its gain now at the plugin's output, linear.
    pub loudness: f64,
    /// Its note-on's serial, larger for a newer note and unique to each.
    pub serial: u64,
    /// Since its note-on; below 0: unknown.
    pub age_ms: f64,
    /// Its cost relative to the plugin's other notes.
    pub weight: f32,
}

#[derive(Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord)]
enum Tier {
    #[default]
    Released,
    Pedaled,
    KeyHeld,
}

/// A candidate with its place in the order worked out: the lower tier goes first, then one not just struck, the less audible, the older.
#[derive(Clone, Copy, Default)]
struct Ranked {
    c: Candidate,
    /// Its place in the pool.
    index: usize,
    tier: Tier,
    struck: bool,
    db: f32,
    audibility: f64,
}
impl Ranked {
    fn new(c: &Candidate, index: usize) -> Ranked {
        let db = level_db(c.loudness);
        let struck = (0.0..STRUCK_MS).contains(&c.age_ms);
        let tier = match c {
            _ if !struck && db < INAUDIBLE_DB => Tier::Released,
            c if c.held => Tier::KeyHeld,
            c if c.pedaled => Tier::Pedaled,
            _ => Tier::Released,
        };
        let aged = if c.age_ms > 0.0 {
            (c.age_ms / 1000.0).min(AGED_SECONDS_MOST) * AGED_DB_PER_SECOND
        } else {
            0.0
        };
        Ranked {
            c: *c,
            index,
            tier,
            struck,
            db,
            audibility: f64::from(db) - aged,
        }
    }
    /// The order within a tier.
    fn order(&self, b: &Ranked) -> Ordering {
        self.struck
            .cmp(&b.struck)
            .then(self.audibility.total_cmp(&b.audibility))
            .then(self.c.serial.cmp(&b.c.serial))
    }
    fn before(&self, b: &Ranked) -> bool {
        self.tier.cmp(&b.tier).then(self.order(b)).is_lt()
    }
}

/// The pool's notes by place; none for a free one.
pub type Pool<'a> = &'a [Option<Candidate>];

/// The notes of a sound whose keys are down, for its reserve.
fn held_of(pool: Pool, context: u32) -> u32 {
    pool.iter()
        .flatten()
        .filter(|c| c.context == context && c.held && !c.ending)
        .count() as u32
}

/// Whether the order never gives this note up for a new one of sound `incoming` (or none): a held mono key, or one within its reserve.
fn kept(pool: Pool, c: &Candidate, limits: &Limits, incoming: Option<u32>) -> bool {
    let settings = limits.of(c.context, c.selected);
    let single = u32::from(settings.flags) & (OSCAIRN_VOICE_BUDGET_MONO | OSCAIRN_VOICE_BUDGET_LEGATO) != 0;
    let reserved = || settings.reserve > 0 && held_of(pool, c.context) <= settings.reserve;
    c.held && (c.mono || single || (Some(c.context) != incoming && reserved()))
}

/// The note to give up for a new one of sound `incoming` (or none), from sound `only` alone if given; none when every one is protected
/// or ending.
pub fn victim(pool: Pool, limits: &Limits, incoming: Option<u32>, only: Option<u32>) -> Option<usize> {
    let mut best: Option<(Ranked, bool, u8)> = None;
    for (i, c) in pool.iter().enumerate().filter_map(|(i, c)| Some((i, c.as_ref()?))) {
        if c.ending || only.is_some_and(|only| c.context != only) || kept(pool, c, limits, incoming) {
            continue;
        }
        let other = incoming.is_some_and(|incoming| c.context != incoming);
        let (r, priority) = (Ranked::new(c, i), limits.of(c.context, c.selected).priority);
        let better = best.as_ref().is_none_or(|(b, b_other, b_priority)| {
            let place = r
                .tier
                .cmp(&b.tier)
                .then(other.cmp(b_other))
                .then(priority.cmp(b_priority));
            place.then(r.order(b)).is_lt()
        });
        if better {
            best = Some((r, other, priority));
        }
    }
    best.map(|(r, ..)| r.index)
}

#[derive(Clone, Copy, Default)]
struct List {
    out: oscairn_voice_budget_importance,
    least: [Ranked; LEAST],
}
impl List {
    fn notes(&self) -> &[Ranked] {
        &self.least[..usize::from(self.out.count)]
    }
    fn insert(&mut self, r: Ranked) {
        let n = usize::from(self.out.count);
        let at = self.notes().partition_point(|l| !r.before(l));
        if at < LEAST {
            let last = n.min(LEAST - 1);
            self.least.copy_within(at..last, at + 1);
            self.least[at] = r;
            self.out.count = (last + 1) as u16;
        }
    }
}

/// Each sound's least important notes in the order they would go with no new note waiting, so that a sound lowered by n gives up the n
/// it listed first. Made after each block ([`Importance::list`]).
#[derive(Default)]
pub struct Importance {
    lists: [List; CONTEXTS],
    count: usize,
}
impl Importance {
    pub fn clear(&mut self) {
        self.count = 0;
    }
    pub fn list(&mut self, pool: Pool, limits: &Limits) {
        self.clear();
        for (i, c) in pool.iter().enumerate().filter_map(|(i, c)| Some((i, c.as_ref()?))) {
            if c.ending {
                continue;
            }
            let known = self.lists[..self.count].iter().position(|l| l.out.context == c.context);
            let k = known.unwrap_or(self.count);
            let Some(l) = self.lists.get_mut(k) else { continue };
            if known.is_none() {
                *l = List::default();
                l.out.context = c.context;
                self.count += 1;
            }
            l.out.voices += 1;
            l.out.weight += c.weight;
            if !kept(pool, c, limits, None) {
                l.insert(Ranked::new(c, i));
            }
        }
        for l in &mut self.lists[..self.count] {
            // past its reserve a sound lists only the held notes beyond it: the least important of them
            let reserve = limits.of(l.out.context, l.least[0].c.selected).reserve;
            let mut spare = if reserve == 0 {
                u32::MAX
            } else {
                held_of(pool, l.out.context).saturating_sub(reserve)
            };
            let mut n = 0;
            for i in 0..usize::from(l.out.count) {
                let r = l.least[i];
                if r.c.held {
                    if spare == 0 {
                        continue;
                    }
                    spare -= 1;
                }
                l.least[n] = r;
                l.out.least[n] = oscairn_voice_budget_least {
                    tier: r.tier as u8,
                    flags: if r.struck { OSCAIRN_VOICE_BUDGET_STRUCK as u8 } else { 0 },
                    age_ms: r.c.age_ms as u16, // (saturates; unknown: 0)
                    level_db: r.db,
                    weight: r.c.weight,
                };
                n += 1;
            }
            l.out.count = n as u16;
        }
    }
    /// The note to give up past a limit the host lowered (from sound `only` alone if given): the first one the last list named that still
    /// sounds in its place and may go now, across sounds by [`victim`]'s order; none when no listed one is left.
    pub fn next(&self, pool: Pool, limits: &Limits, only: Option<u32>) -> Option<usize> {
        let mut best: Option<(&Ranked, u8)> = None;
        for l in self.lists[..self.count]
            .iter()
            .filter(|l| only.is_none_or(|only| l.out.context == only))
        {
            let sounding = l.notes().iter().find_map(|r| {
                let c = pool.get(r.index)?.as_ref()?;
                let same = !c.ending && c.serial == r.c.serial && c.context == r.c.context;
                (same && !kept(pool, c, limits, None)).then(|| (r, limits.of(c.context, c.selected).priority))
            });
            let Some((r, priority)) = sounding else { continue };
            let better = best.is_none_or(|(b, b_priority)| {
                r.tier
                    .cmp(&b.tier)
                    .then(priority.cmp(&b_priority))
                    .then(r.order(b))
                    .is_lt()
            });
            if better {
                best = Some((r, priority));
            }
        }
        best.map(|(r, _)| r.index)
    }
    pub fn write(&self, out: &mut [oscairn_voice_budget_importance]) -> u32 {
        let lists = self.lists[..self.count].iter();
        out.iter_mut().zip(lists).map(|(out, l)| *out = l.out).count() as u32
    }
}
