//! Finding a way (docs/architecture/06-world-systems.md, "Навигация"; ADR-078).

use vf_sys as sys;

use crate::ecs::Component;
use crate::schema::DVec3;

/// The engine finds a way to `goal` over the blocks and moves the entity along it: walks, jumps, climbs
/// ladders, looks for another way when the blocks change. Needs a [`Body`](crate::Body) and a
/// [`Velocity`](crate::Velocity). Where to go is up to the game: write `goal` as often as you like.
///
/// ```ignore
/// walk.go(hero.pos);
/// if walk.arrived() { /* bite */ }
/// ```
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:walk")]
pub struct Walk {
    /// Metres: where the feet shall stand.
    pub goal: DVec3,
    /// Metres per second.
    pub speed: f32,
    /// Arrived so close to the goal.
    pub near: f32,
    /// Jumps up so high, up to 1.25; 0: does not jump.
    pub jump: f32,
    /// Goes down an edge so high.
    pub drop: f32,
    /// Degrees per second towards its way; 0: the game turns it.
    pub turn: f32,
    /// 0: stands still.
    pub on: u32,
    /// Written by the engine: `vf::sys::VF_WALK_*`.
    pub state: u32,
}

impl Component for Walk {
    const NAME: &'static str = sys::VF_COMPONENT_WALK;
}
const _: () = assert!(size_of::<Walk>() == size_of::<sys::VfWalk>());

impl Default for Walk {
    fn default() -> Self {
        Self {
            goal: DVec3::default(),
            speed: 3.0,
            near: 0.5,
            jump: 1.1,
            drop: 3.0,
            turn: 540.0,
            on: 0,
            state: sys::VF_WALK_IDLE,
        }
    }
}

impl Walk {
    pub fn go(&mut self, goal: DVec3) {
        (self.goal, self.on) = (goal, 1);
    }

    pub fn stop(&mut self) {
        self.on = 0;
    }

    pub fn arrived(&self) -> bool {
        self.on != 0 && self.state == sys::VF_WALK_ARRIVED
    }

    /// The goal cannot be reached now; the entity stands as near as it could get and tries again by itself.
    pub fn no_way(&self) -> bool {
        self.on != 0 && self.state == sys::VF_WALK_NO_WAY
    }
}
