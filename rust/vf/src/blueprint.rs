//! Buildings: blueprints and what the terrain built (docs/architecture/06-world-systems.md; ADR-093).
//!
//! ```ignore
//! // The ghost of a house, its materials, and the house itself:
//! let house = vf::Blueprint::read("own:house", turns)?;
//! for (kind, n) in house.materials()? { /* … */ }
//! ctx.voxels_mut().edit(&house.edits(corner).collect::<Vec<_>>())?;
//!
//! // Chests of a dungeon, once, when its chunk is made:
//! for chunk in ctx.events::<vf::ChunkLoaded>()?.iter().filter(|c| c.fresh != 0) {
//!     for m in vf::site_markers(chunk.area())? { /* m.name, m.pos, m.facing */ }
//! }
//! ```

use vf_sys as sys;

use crate::voxel::{BLOCKS, VoxelEdit};
use crate::{Error, IVec3, Result, StringId};

/// A piece of the world, turned: from a content pack (`"pack:tower"`) or saved by `world.blueprint.save`
/// (`"own:house"`).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Blueprint {
    pub size: IVec3,
    /// The layer that stands on the ground; those below are cellar.
    pub ground: i32,
    /// States by x, then z, then y; [`Blueprint::KEEP`] leaves the world as it is. Never store them, their
    /// numbers depend on the content.
    pub states: Vec<u32>,
}

impl Blueprint {
    pub const KEEP: u32 = sys::VF_BLUEPRINT_KEEP;

    /// `turns`: quarters clockwise, seen from above; doors and stairs turn too.
    pub fn read(name: &str, turns: u32) -> Result<Self> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.blueprint_read.ok_or_else(|| Error::not_implemented("blueprint_read"))?;
        let (e, name) = (crate::engine::engine(), sys::VfStr::from_str(name));
        let (mut size, mut ground) = (sys::VfIVec3::default(), 0);
        // SAFETY: a null `out_states` asks for the size only.
        Error::check(unsafe { read(e, name, turns, &mut size, &mut ground, core::ptr::null_mut(), 0) })?;
        let mut states = vec![0; size.x as usize * size.y as usize * size.z as usize];
        // SAFETY: `states` is valid for its length, which the engine checks.
        Error::check(unsafe {
            read(e, name, turns, &mut size, &mut ground, states.as_mut_ptr(), states.len())
        })?;
        Ok(Self { size: IVec3 { x: size.x, y: size.y, z: size.z }, ground, states })
    }

    /// Every voxel that it sets, with its ground layer on the height of `corner`: 65536 at most go into one
    /// `edit`.
    pub fn edits(&self, corner: IVec3) -> impl Iterator<Item = VoxelEdit> + '_ {
        let (w, d) = (self.size.x.max(1), self.size.z.max(1));
        self.states.iter().enumerate().filter(|(_, s)| **s != Self::KEEP).map(move |(i, s)| {
            let i = i as i32;
            let pos = sys::VfIVec3 {
                x: corner.x + i % w,
                y: corner.y - self.ground + i / (w * d),
                z: corner.z + i / w % d,
            };
            VoxelEdit { pos, channel: BLOCKS, value: *s }
        })
    }

    /// Types of blocks and how many of each, without air; the most used first.
    pub fn materials(&self) -> Result<Vec<(StringId, u32)>> {
        let mut states: Vec<u32> =
            self.states.iter().copied().filter(|s| *s != Self::KEEP && *s != 0).collect();
        states.sort_unstable();
        let mut count: Vec<(u32, u32)> = Vec::new();
        for s in states {
            match count.last_mut() {
                Some((last, n)) if *last == s => *n += 1,
                _ => count.push((s, 1)),
            }
        }
        let kinds = crate::voxel::info(&count.iter().map(|c| c.0).collect::<Vec<_>>())?;
        let mut out: Vec<(StringId, u32)> = Vec::new();
        for (kind, (_, n)) in kinds.iter().zip(count) {
            match out.iter_mut().find(|o| o.0 == kind.kind) {
                Some(o) => o.1 += n,
                None => out.push((kind.kind, n)),
            }
        }
        out.sort_by_key(|o| core::cmp::Reverse(o.1)); // stable: equal ones stay in the order of the states
        Ok(out)
    }
}

/// A named place in a building of the terrain, see [`site_markers`].
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct SiteMarker {
    pub name: StringId,
    /// The kind of site in the recipe: `"tower"`.
    pub site: StringId,
    pub pos: IVec3,
    /// 0..5: north (-Z), east (+X), south, west, up, down.
    pub facing: u32,
}

/// Markers of the buildings that the terrain has in a box (max exclusive, up to 4096 wide). Computed from the
/// seed: they are there whether the chunks are loaded or not, and whatever the players did to the building.
/// Use it once per place: when a chunk comes with `fresh` set.
pub fn site_markers(area: sys::VfIBox) -> Result<Vec<SiteMarker>> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let read = api.site_markers.ok_or_else(|| Error::not_implemented("site_markers"))?;
    let mut out: Vec<sys::VfSiteMarker> = Vec::new();
    let mut n = 0;
    loop {
        // SAFETY: `out` is valid for its length.
        let r = unsafe { read(crate::engine::engine(), area, out.as_mut_ptr(), out.len() as u32, &mut n) };
        if r != sys::VF_ERR_BUFFER_TOO_SMALL || n as usize <= out.len() {
            Error::check(r)?;
            break;
        }
        out.resize(n as usize, Default::default());
    }
    out.truncate(n as usize);
    Ok(out
        .iter()
        .map(|m| SiteMarker {
            name: StringId(m.name),
            site: StringId(m.site),
            pos: IVec3 { x: m.pos.x, y: m.pos.y, z: m.pos.z },
            facing: m.facing,
        })
        .collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn edits_go_by_x_then_z_then_y() {
        let b =
            Blueprint { size: IVec3 { x: 2, y: 2, z: 1 }, ground: 1, states: vec![5, Blueprint::KEEP, 0, 7] };
        let e: Vec<_> =
            b.edits(IVec3 { x: 10, y: 20, z: 30 }).map(|e| (e.pos.x, e.pos.y, e.pos.z, e.value)).collect();
        assert_eq!(e, [(10, 19, 30, 5), (10, 20, 30, 0), (11, 20, 30, 7)]);
    }
}
