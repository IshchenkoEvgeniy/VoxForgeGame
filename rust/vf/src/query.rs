//! Component queries of systems: [`Read`], [`Write`], [`OptRead`], [`OptWrite`] and [`Iter`].
//!
//! The engine calls a system once per archetype table (or a row slice of it), never once per
//! entity. `Iter` turns the table's columns into plain Rust references without copies, so the loop
//! body compiles to an ordinary slice loop.
//!
//! ```ignore
//! fn hunger(ctx: &mut vf::SysCtx, it: vf::Iter<(vf::Write<Needs>, vf::Read<Metabolism>)>) -> vf::Result<()> {
//!     let dt = ctx.dt() * 10.0; // the system runs with every(10): each entity once per 10 ticks
//!     for (needs, meta) in it {
//!         needs.hunger = (needs.hunger + meta.rate * dt).min(1.0);
//!     }
//!     Ok(())
//! }
//! ```

use core::ffi::c_void;
use core::marker::PhantomData;
use vf_sys as sys;

use crate::Result;
use crate::ecs::{Component, Entity, component_id};

/// Reads component `C` (`&C`).
pub struct Read<C>(PhantomData<C>);
/// Writes component `C` in place (`&mut C`).
pub struct Write<C>(PhantomData<C>);
/// Reads `C` where present (`Option<&C>`); entities without `C` still match.
pub struct OptRead<C>(PhantomData<C>);
/// Writes `C` where present (`Option<&mut C>`).
pub struct OptWrite<C>(PhantomData<C>);

/// One column term of a query.
///
/// # Safety
/// `fetch` must interpret the column exactly as the engine lays it out for `ACCESS`.
pub unsafe trait Term: 'static {
    const ACCESS: u32;
    type Item<'a>;
    fn component_id() -> Result<sys::VfComponentId>;
    /// # Safety
    /// `col` is the column of this term in the current table (NULL only for optional terms) and
    /// `i` is a row index below the table's count, fetched at most once per call for writes.
    unsafe fn fetch<'a>(col: *mut c_void, i: usize) -> Self::Item<'a>;
}

// SAFETY: a READ column is an array of C; the engine never passes NULL for it.
unsafe impl<C: Component> Term for Read<C> {
    const ACCESS: u32 = sys::VF_ACCESS_READ;
    type Item<'a> = &'a C;
    fn component_id() -> Result<sys::VfComponentId> {
        component_id::<C>()
    }
    unsafe fn fetch<'a>(col: *mut c_void, i: usize) -> &'a C {
        // SAFETY: see the trait contract.
        unsafe { &*col.cast::<C>().add(i) }
    }
}

// SAFETY: a WRITE column is an array of C owned by this system for the call.
unsafe impl<C: Component> Term for Write<C> {
    const ACCESS: u32 = sys::VF_ACCESS_WRITE;
    type Item<'a> = &'a mut C;
    fn component_id() -> Result<sys::VfComponentId> {
        component_id::<C>()
    }
    unsafe fn fetch<'a>(col: *mut c_void, i: usize) -> &'a mut C {
        // SAFETY: see the trait contract; each row is yielded once, so the borrows are disjoint.
        unsafe { &mut *col.cast::<C>().add(i) }
    }
}

// SAFETY: as Read, but the column is NULL in tables without C.
unsafe impl<C: Component> Term for OptRead<C> {
    const ACCESS: u32 = sys::VF_ACCESS_OPTIONAL_READ;
    type Item<'a> = Option<&'a C>;
    fn component_id() -> Result<sys::VfComponentId> {
        component_id::<C>()
    }
    unsafe fn fetch<'a>(col: *mut c_void, i: usize) -> Option<&'a C> {
        // SAFETY: see the trait contract.
        (!col.is_null()).then(|| unsafe { &*col.cast::<C>().add(i) })
    }
}

// SAFETY: as Write, but the column is NULL in tables without C.
unsafe impl<C: Component> Term for OptWrite<C> {
    const ACCESS: u32 = sys::VF_ACCESS_OPTIONAL_WRITE;
    type Item<'a> = Option<&'a mut C>;
    fn component_id() -> Result<sys::VfComponentId> {
        component_id::<C>()
    }
    unsafe fn fetch<'a>(col: *mut c_void, i: usize) -> Option<&'a mut C> {
        // SAFETY: see the trait contract.
        (!col.is_null()).then(|| unsafe { &mut *col.cast::<C>().add(i) })
    }
}

/// The column terms of a system: `()`, one term (`Write<A>`) or a tuple of up to 10 terms.
/// Filters without data are added on the builder: `.with::<Tag>()`, `.without::<Dead>()`.
///
/// # Safety
/// `terms` and `fetch` must agree on the order and kind of the columns.
pub unsafe trait Query: 'static {
    /// Number of columns.
    const LEN: usize;
    type Item<'a>;
    #[doc(hidden)]
    fn terms(out: &mut Vec<sys::VfTermDesc>) -> Result<()>;
    #[doc(hidden)]
    /// # Safety
    /// `cols` holds `LEN` columns of the current table and `i` is below its row count.
    unsafe fn fetch<'a>(cols: *const *mut c_void, i: usize) -> Self::Item<'a>;
}

// SAFETY: no columns.
unsafe impl Query for () {
    const LEN: usize = 0;
    type Item<'a> = ();
    fn terms(_out: &mut Vec<sys::VfTermDesc>) -> Result<()> {
        Ok(())
    }
    unsafe fn fetch<'a>(_cols: *const *mut c_void, _i: usize) -> Self::Item<'a> {}
}

// SAFETY: one column, the term's.
unsafe impl<T: Term> Query for T {
    const LEN: usize = 1;
    type Item<'a> = T::Item<'a>;
    fn terms(out: &mut Vec<sys::VfTermDesc>) -> Result<()> {
        out.push(sys::VfTermDesc { component: T::component_id()?, access: T::ACCESS });
        Ok(())
    }
    unsafe fn fetch<'a>(cols: *const *mut c_void, i: usize) -> T::Item<'a> {
        // SAFETY: forwarded contract.
        unsafe { T::fetch(*cols, i) }
    }
}

macro_rules! query_tuple {
    ($len:expr; $($t:ident $i:tt),+) => {
        // SAFETY: columns are registered and fetched in tuple order.
        unsafe impl<$($t: Term),+> Query for ($($t,)+) {
            const LEN: usize = $len;
            type Item<'a> = ($($t::Item<'a>,)+);
            fn terms(out: &mut Vec<sys::VfTermDesc>) -> Result<()> {
                $( out.push(sys::VfTermDesc { component: $t::component_id()?, access: $t::ACCESS }); )+
                Ok(())
            }
            unsafe fn fetch<'a>(cols: *const *mut c_void, i: usize) -> Self::Item<'a> {
                // SAFETY: forwarded contract; column $i belongs to term $i.
                unsafe { ($($t::fetch(*cols.add($i), i),)+) }
            }
        }
    };
}
query_tuple!(1; A 0);
query_tuple!(2; A 0, B 1);
query_tuple!(3; A 0, B 1, C 2);
query_tuple!(4; A 0, B 1, C 2, D 3);
query_tuple!(5; A 0, B 1, C 2, D 3, E 4);
query_tuple!(6; A 0, B 1, C 2, D 3, E 4, F 5);
query_tuple!(7; A 0, B 1, C 2, D 3, E 4, F 5, G 6);
query_tuple!(8; A 0, B 1, C 2, D 3, E 4, F 5, G 6, H 7);
query_tuple!(9; A 0, B 1, C 2, D 3, E 4, F 5, G 6, H 7, I 8);
query_tuple!(10; A 0, B 1, C 2, D 3, E 4, F 5, G 6, H 7, I 8, J 9);

/// The rows of one table handed to a system call. Consume it with `for item in it`, or use
/// [`Iter::with_entities`] to get the entity of each row.
pub struct Iter<'a, Q: Query> {
    count: usize,
    entities: *const Entity,
    columns: *const *mut c_void,
    _call: PhantomData<(&'a mut (), Q)>,
}

impl<'a, Q: Query> Iter<'a, Q> {
    /// # Safety
    /// `it` is the engine's iterator of the current call and has `Q::LEN` columns (or no rows).
    pub(crate) unsafe fn new(it: &sys::VfIter) -> Self {
        Self {
            count: it.count as usize,
            entities: it.entities.cast(),
            columns: it.columns.cast(),
            _call: PhantomData,
        }
    }

    /// Number of rows in this call.
    pub fn len(&self) -> usize {
        self.count
    }

    pub fn is_empty(&self) -> bool {
        self.count == 0
    }

    /// The entities of the rows, in row order.
    pub fn entities(&self) -> &[Entity] {
        if self.count == 0 {
            return &[];
        }
        // SAFETY: the engine passes `count` entities valid for the call.
        unsafe { core::slice::from_raw_parts(self.entities, self.count) }
    }

    /// Rows paired with their entity: `for (e, (pos, vel)) in it.with_entities()`.
    pub fn with_entities(self) -> impl Iterator<Item = (Entity, Q::Item<'a>)> + 'a {
        let entities = self.entities;
        self.into_iter().enumerate().map(move |(i, item)| {
            // SAFETY: i < count; entities are valid for the call.
            (unsafe { *entities.add(i) }, item)
        })
    }
}

/// Iterator over the rows of an [`Iter`].
pub struct Rows<'a, Q: Query> {
    next: usize,
    count: usize,
    columns: *const *mut c_void,
    _call: PhantomData<(&'a mut (), Q)>,
}

impl<'a, Q: Query> Iterator for Rows<'a, Q> {
    type Item = Q::Item<'a>;

    #[inline]
    fn next(&mut self) -> Option<Self::Item> {
        if self.next >= self.count {
            return None;
        }
        let i = self.next;
        self.next += 1;
        // SAFETY: i < count and every row index is yielded once (disjoint &mut borrows).
        Some(unsafe { Q::fetch(self.columns, i) })
    }

    fn size_hint(&self) -> (usize, Option<usize>) {
        let n = self.count - self.next;
        (n, Some(n))
    }
}

impl<Q: Query> ExactSizeIterator for Rows<'_, Q> {}

impl<'a, Q: Query> IntoIterator for Iter<'a, Q> {
    type Item = Q::Item<'a>;
    type IntoIter = Rows<'a, Q>;

    fn into_iter(self) -> Rows<'a, Q> {
        Rows { next: 0, count: self.count, columns: self.columns, _call: PhantomData }
    }
}
