//! Type schemas: how the engine sees a Rust struct (field names, kinds, offsets, docs, defaults).
//!
//! The engine never interprets game structs by guessing: every struct it reads or writes —
//! command arguments, resources, (phase 2) components — carries a schema produced by
//! `#[derive(vf::Schema)]`. From it the engine decodes JSON (RPC/MCP), produces JSON Schema for
//! tools and AI, and migrates data when a struct changes across a hot reload.

use vf_sys as sys;

/// A field type the engine understands. Implemented for primitives, [`StringId`], vectors and
/// fixed arrays of those.
///
/// # Safety
/// `KIND` must describe the exact in-memory representation of `Self` (`LEN` elements of the
/// kind's C type, contiguous).
pub unsafe trait FieldType: Copy + 'static {
    const KIND: u32;
    const LEN: u32 = 1;
}

macro_rules! field_types {
    ($($t:ty => $k:ident),* $(,)?) => {$(
        // SAFETY: the Rust type has the same size and representation as the C type of the kind.
        unsafe impl FieldType for $t { const KIND: u32 = sys::$k; }
    )*};
}
field_types! {
    bool => VF_FIELD_BOOL, u8 => VF_FIELD_U8, u16 => VF_FIELD_U16, u32 => VF_FIELD_U32,
    u64 => VF_FIELD_U64, i8 => VF_FIELD_I8, i16 => VF_FIELD_I16, i32 => VF_FIELD_I32,
    i64 => VF_FIELD_I64, f32 => VF_FIELD_F32, f64 => VF_FIELD_F64,
    StringId => VF_FIELD_STRING_ID, sys::VfIVec3 => VF_FIELD_IVEC3, sys::VfVec3 => VF_FIELD_VEC3,
    sys::VfDVec3 => VF_FIELD_DVEC3, sys::VfIBox => VF_FIELD_IBOX,
}

// SAFETY: an array is LEN contiguous elements of T, which itself is T::LEN elements of the kind.
unsafe impl<T: FieldType, const N: usize> FieldType for [T; N] {
    const KIND: u32 = T::KIND;
    const LEN: u32 = T::LEN * N as u32;
}

/// A struct with an engine-visible schema. Derive it: `#[derive(Clone, Copy, vf::Schema)]` plus
/// `#[repr(C)]`. Doc comments become descriptions in `cmd.describe` and in MCP tool schemas.
///
/// # Safety
/// `type_desc` must describe `Self` exactly. Only the derive macro should implement this.
pub unsafe trait Schema: Copy + 'static {
    fn type_desc() -> &'static sys::VfTypeDesc;
}

#[doc(hidden)]
pub struct StaticFields<const N: usize>(pub [sys::VfFieldDesc; N]);
// SAFETY: immutable data pointing only to 'static strings and statics.
unsafe impl<const N: usize> Sync for StaticFields<N> {}

#[doc(hidden)]
pub struct StaticTypeDesc(pub sys::VfTypeDesc);
// SAFETY: immutable data pointing only to 'static strings and statics.
unsafe impl Sync for StaticTypeDesc {}

/// An interned string: a `u32` handle into the engine's string table. Strings in commands,
/// resources and components are always `StringId` (fixed size, cheap to copy and compare).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash, PartialOrd, Ord)]
#[repr(transparent)]
pub struct StringId(pub u32);

impl StringId {
    /// The empty string (id 0).
    pub const EMPTY: StringId = StringId(0);

    /// Interns `s` (idempotent: the same text always yields the same id).
    pub fn new(s: &str) -> StringId {
        match crate::engine::api().and_then(|api| api.string_intern) {
            // SAFETY: the string is valid for the call; the engine copies it.
            Some(f) => StringId(unsafe { f(crate::engine::engine(), sys::VfStr::from_str(s)) }),
            None => StringId::EMPTY,
        }
    }

    /// The text. Interned strings live as long as the engine process.
    pub fn as_str(self) -> &'static str {
        match crate::engine::api().and_then(|api| api.string_get) {
            // SAFETY: the engine's string table is append-only and lives for the whole process, so
            // the returned bytes stay valid and unchanged after this call.
            Some(f) => unsafe { f(crate::engine::engine(), self.0).as_str() },
            None => "",
        }
    }

    pub fn is_empty(self) -> bool {
        self.0 == 0
    }
}

impl core::fmt::Display for StringId {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        f.write_str(self.as_str())
    }
}

pub type IVec3 = sys::VfIVec3;
pub type Vec3 = sys::VfVec3;
pub type DVec3 = sys::VfDVec3;
pub type IBox = sys::VfIBox;
