//! Tables of the game from content packs: items, recipes, quests (docs/architecture/08, "Таблицы игры").
//!
//! The game declares the shape of a row, the engine reads `<pack>/<kind>/*.toml`, checks every value and
//! reference and names the file and the line of a mistake. A new row needs no code.
//!
//! ```ignore
//! #[derive(Clone, Copy, Debug, vf::Schema)]
//! #[repr(C)]
//! #[vf(name = "mygame:item")]
//! pub struct Item {
//!     #[vf(default = 64)]
//!     pub stack: u32,
//!     #[vf(registry = "voxel_types")]
//!     pub places: vf::StringId,
//! }
//! impl vf::Content for Item { const KIND: &'static str = "items"; }
//! // in init: app.content::<Item>()?;
//! // in a system: let items = ctx.content::<Item>()?; items.get(id)
//! ```

use vf_sys as sys;

use crate::game::App;
use crate::schema::{Schema, StringId};
use crate::system::SysCtx;
use crate::{Error, Result};

/// A row of a table that content packs fill.
pub trait Content: Schema {
    /// The folder of a pack and the name of the table: `"items"`.
    const KIND: &'static str;
}

/// All rows of a kind, sorted by name. Rows never change during a tick.
#[derive(Clone, Copy)]
pub struct Rows<'a, T> {
    names: &'a [StringId],
    rows: &'a [T],
}

impl<'a, T> Rows<'a, T> {
    pub fn len(&self) -> usize {
        self.rows.len()
    }

    pub fn is_empty(&self) -> bool {
        self.rows.is_empty()
    }

    /// The row `"pack:name"`.
    pub fn get(&self, name: StringId) -> Option<&'a T> {
        self.names.iter().position(|n| *n == name).map(|i| &self.rows[i])
    }

    pub fn iter(&self) -> impl Iterator<Item = (StringId, &'a T)> + use<'a, T> {
        self.names.iter().copied().zip(self.rows)
    }
}

impl App {
    /// Declares a table that content packs fill.
    pub fn content<T: Content>(&mut self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register =
            api.content_schema_register.ok_or_else(|| Error::not_implemented("content_schema_register"))?;
        // SAFETY: the description is 'static; the engine copies it.
        Error::check(unsafe {
            register(crate::engine::engine(), sys::VfStr::from_str(T::KIND), T::type_desc())
        })
    }
}

impl SysCtx<'_> {
    /// The rows of a table declared with [`App::content`].
    pub fn content<T: Content>(&self) -> Result<Rows<'_, T>> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.content_rows.ok_or_else(|| Error::not_implemented("content_rows"))?;
        let (mut rows, mut names, mut count) = (core::ptr::null(), core::ptr::null(), 0);
        // SAFETY: valid string and out-pointers for the call.
        Error::check(unsafe {
            read(
                crate::engine::engine(),
                sys::VfStr::from_str(T::KIND),
                size_of::<T>() as u32,
                &mut rows,
                &mut names,
                &mut count,
            )
        })?;
        if count == 0 {
            return Ok(Rows { names: &[], rows: &[] });
        }
        // SAFETY: the engine checked the size and keeps both arrays unchanged until this invocation
        // returns, which `&self` cannot outlive; its storage is aligned to 8 bytes, the limit of a row;
        // StringId is a transparent u32.
        unsafe {
            Ok(Rows {
                names: core::slice::from_raw_parts(names.cast(), count as usize),
                rows: core::slice::from_raw_parts(rows.cast(), count as usize),
            })
        }
    }
}
