//! `#[derive(Schema)]` for the `vf` crate.
//!
//! Written against the bare `proc_macro` API (no `syn`/`quote`): the input grammar is tiny — a
//! non-generic `#[repr(C)]` struct with named fields — and the project avoids third-party
//! dependencies without an ADR (AGENTS.md).
//!
//! ```ignore
//! /// Makes the game say something (doc becomes the command/resource description).
//! #[derive(Clone, Copy, vf::Schema)]
//! #[repr(C)]
//! #[vf(name = "mygame.say")]                // optional type name (default: struct name)
//! pub struct Say {
//!     /// What to say.
//!     pub text: vf::StringId,
//!     /// How many times.
//!     #[vf(default = 1)]
//!     pub times: u32,
//!     #[vf(registry = "items")]              // the text names a row there (content tables)
//!     #[vf(renamed_from = "loud")]           // migration hint for saved/hot-reloaded data
//!     pub shout: bool,
//! }
//! ```

use proc_macro::{Delimiter, Group, Spacing, TokenStream, TokenTree};

#[proc_macro_derive(Schema, attributes(vf))]
pub fn derive_schema(input: TokenStream) -> TokenStream {
    match expand(input) {
        Ok(code) => code.parse().expect("vf-macros generated invalid Rust"),
        Err(msg) => format!("::core::compile_error!({msg:?});").parse().expect("compile_error"),
    }
}

struct Field {
    name: String,
    ty: String,
    docs: Vec<String>,
    default: Option<String>,
    renamed_from: Option<String>,
    registry: Option<String>,
}

#[derive(Default)]
struct Attrs {
    docs: Vec<String>,
    repr_c: bool,
    name: Option<String>,
    default: Option<String>,
    renamed_from: Option<String>,
    registry: Option<String>,
}

fn expand(input: TokenStream) -> Result<String, String> {
    let tokens: Vec<TokenTree> = input.into_iter().collect();
    let mut i = 0;
    let attrs = parse_attrs(&tokens, &mut i)?;
    skip_visibility(&tokens, &mut i);

    match tokens.get(i) {
        Some(TokenTree::Ident(id)) if id.to_string() == "struct" => i += 1,
        _ => return Err("derive(Schema) supports structs only".into()),
    }
    let name = match tokens.get(i) {
        Some(TokenTree::Ident(id)) => id.to_string(),
        _ => return Err("derive(Schema): expected struct name".into()),
    };
    i += 1;
    let body = match tokens.get(i) {
        Some(TokenTree::Group(g)) if g.delimiter() == Delimiter::Brace => g.clone(),
        Some(TokenTree::Punct(p)) if p.as_char() == '<' => {
            return Err(format!("derive(Schema) on `{name}`: generic structs are not supported"));
        }
        _ => return Err(format!("derive(Schema) on `{name}`: only structs with named fields are supported")),
    };
    if !attrs.repr_c {
        return Err(format!(
            "derive(Schema) on `{name}`: add #[repr(C)] (the engine reads the struct by offset)"
        ));
    }
    if attrs.default.is_some() || attrs.renamed_from.is_some() {
        return Err(format!("derive(Schema) on `{name}`: `default`/`renamed_from` belong on fields"));
    }
    let fields = parse_fields(&name, &body)?;
    Ok(generate(&name, &attrs, &fields))
}

fn parse_attrs(tokens: &[TokenTree], i: &mut usize) -> Result<Attrs, String> {
    let mut attrs = Attrs::default();
    while let Some(TokenTree::Punct(p)) = tokens.get(*i) {
        if p.as_char() != '#' {
            break;
        }
        let Some(TokenTree::Group(g)) = tokens.get(*i + 1) else {
            break;
        };
        if g.delimiter() != Delimiter::Bracket {
            break;
        }
        *i += 2;
        let inner: Vec<TokenTree> = g.stream().into_iter().collect();
        let Some(TokenTree::Ident(head)) = inner.first() else {
            continue;
        };
        match head.to_string().as_str() {
            "doc" => {
                if let Some(TokenTree::Literal(lit)) = inner.get(2) {
                    attrs.docs.push(doc_text(&lit.to_string()));
                }
            }
            "repr" => {
                if let Some(TokenTree::Group(args)) = inner.get(1) {
                    attrs.repr_c |= args.stream().into_iter().any(|t| t.to_string() == "C");
                }
            }
            "vf" => {
                let Some(TokenTree::Group(args)) = inner.get(1) else {
                    return Err("expected #[vf(...)]".into());
                };
                parse_vf_args(args, &mut attrs)?;
            }
            _ => {}
        }
    }
    Ok(attrs)
}

/// `#[vf(name = "x", default = <expr>, renamed_from = "y")]`
fn parse_vf_args(group: &Group, attrs: &mut Attrs) -> Result<(), String> {
    let tokens: Vec<TokenTree> = group.stream().into_iter().collect();
    for item in split_top_level(&tokens, ',') {
        if item.is_empty() {
            continue;
        }
        let key = match &item[0] {
            TokenTree::Ident(id) => id.to_string(),
            other => return Err(format!("#[vf(...)]: unexpected `{other}`")),
        };
        let is_eq = matches!(item.get(1), Some(TokenTree::Punct(p)) if p.as_char() == '=');
        if !is_eq || item.len() < 3 {
            return Err(format!("#[vf({key} = ...)]: expected `=` and a value"));
        }
        let value: String = tokens_to_string(&item[2..]);
        match key.as_str() {
            "name" => {
                attrs.name = Some(string_literal(&value).ok_or("#[vf(name = \"...\")] expects a string")?)
            }
            "renamed_from" => {
                attrs.renamed_from =
                    Some(string_literal(&value).ok_or("#[vf(renamed_from = \"...\")] expects a string")?)
            }
            "registry" => {
                attrs.registry =
                    Some(string_literal(&value).ok_or("#[vf(registry = \"...\")] expects a string")?)
            }
            "default" => attrs.default = Some(value),
            _ => {
                return Err(format!(
                    "#[vf(...)]: unknown key `{key}` (known: name, default, registry, renamed_from)"
                ));
            }
        }
    }
    Ok(())
}

fn skip_visibility(tokens: &[TokenTree], i: &mut usize) {
    if let Some(TokenTree::Ident(id)) = tokens.get(*i)
        && id.to_string() == "pub"
    {
        *i += 1;
        if let Some(TokenTree::Group(g)) = tokens.get(*i)
            && g.delimiter() == Delimiter::Parenthesis
        {
            *i += 1;
        }
    }
}

fn parse_fields(struct_name: &str, body: &Group) -> Result<Vec<Field>, String> {
    let tokens: Vec<TokenTree> = body.stream().into_iter().collect();
    let mut fields = Vec::new();
    for item in split_top_level(&tokens, ',') {
        if item.is_empty() {
            continue;
        }
        let mut i = 0;
        let attrs = parse_attrs(&item, &mut i)?;
        skip_visibility(&item, &mut i);
        let name = match item.get(i) {
            Some(TokenTree::Ident(id)) => id.to_string(),
            _ => return Err(format!("derive(Schema) on `{struct_name}`: expected a field name")),
        };
        let colon = matches!(item.get(i + 1), Some(TokenTree::Punct(p)) if p.as_char() == ':');
        if !colon || item.len() <= i + 2 {
            return Err(format!("derive(Schema) on `{struct_name}`: expected `{name}: Type`"));
        }
        if attrs.name.is_some() {
            return Err(format!("field `{name}`: #[vf(name)] is not supported on fields yet"));
        }
        fields.push(Field {
            name: name.trim_start_matches("r#").to_owned(),
            ty: tokens_to_string(&item[i + 2..]),
            docs: attrs.docs,
            default: attrs.default,
            renamed_from: attrs.renamed_from,
            registry: attrs.registry,
        });
    }
    Ok(fields)
}

/// Splits on `sep` outside of `<...>` (groups are single token trees already).
fn split_top_level(tokens: &[TokenTree], sep: char) -> Vec<Vec<TokenTree>> {
    let mut out = vec![Vec::new()];
    let mut angle = 0i32;
    for t in tokens {
        if let TokenTree::Punct(p) = t {
            match p.as_char() {
                '<' => angle += 1,
                '>' if angle > 0 => angle -= 1,
                c if c == sep && angle == 0 && p.spacing() == Spacing::Alone => {
                    out.push(Vec::new());
                    continue;
                }
                _ => {}
            }
        }
        out.last_mut().expect("non-empty").push(t.clone());
    }
    out
}

fn tokens_to_string(tokens: &[TokenTree]) -> String {
    tokens.iter().cloned().collect::<TokenStream>().to_string()
}

/// `"text"` -> `text` (escapes kept, so the result can be re-wrapped in quotes).
fn string_literal(lit: &str) -> Option<String> {
    let s = lit.trim();
    (s.len() >= 2 && s.starts_with('"') && s.ends_with('"')).then(|| s[1..s.len() - 1].to_owned())
}

/// Doc comments arrive as `" text"`; drop the quotes and the conventional leading space.
fn doc_text(lit: &str) -> String {
    match string_literal(lit) {
        Some(s) => s.strip_prefix(' ').unwrap_or(&s).to_owned(),
        None => String::new(), // raw string docs are rare; skip rather than mis-escape
    }
}

fn generate(name: &str, attrs: &Attrs, fields: &[Field]) -> String {
    let type_name = attrs.name.clone().unwrap_or_else(|| name.to_owned());
    let type_doc = attrs.docs.join("\\n");
    let n = fields.len();
    let mut statics = String::new();
    let mut descs = String::new();
    for (idx, f) in fields.iter().enumerate() {
        let default_ptr = match &f.default {
            Some(expr) => {
                statics.push_str(&format!("static __VF_DEFAULT_{idx}: {ty} = {expr};\n", ty = f.ty));
                format!("&__VF_DEFAULT_{idx} as *const {ty} as *const ::core::ffi::c_void", ty = f.ty)
            }
            None => "::core::ptr::null()".to_owned(),
        };
        let renamed = match &f.renamed_from {
            Some(r) => format!("::vf::sys::VfStr::from_str(\"{r}\")"),
            None => "::vf::sys::VfStr::EMPTY".to_owned(),
        };
        let registry = match &f.registry {
            Some(r) => format!("::vf::sys::VfStr::from_str(\"{r}\")"),
            None => "::vf::sys::VfStr::EMPTY".to_owned(),
        };
        descs.push_str(&format!(
            "::vf::sys::VfFieldDesc {{
                name: ::vf::sys::VfStr::from_str(\"{fname}\"),
                r#type: <{ty} as ::vf::schema::FieldType>::KIND,
                offset: ::core::mem::offset_of!({name}, {fname}) as u32,
                array_len: <{ty} as ::vf::schema::FieldType>::LEN,
                flags: 0,
                doc: ::vf::sys::VfStr::from_str(\"{doc}\"),
                registry_name: {registry},
                renamed_from: {renamed},
                nested: ::core::ptr::null(),
                default_value: {default_ptr},
            }},\n",
            fname = f.name,
            ty = f.ty,
            doc = f.docs.join("\\n"),
        ));
    }
    format!(
        "#[allow(unsafe_code, non_upper_case_globals)]
        // SAFETY: generated from the struct definition: offsets come from offset_of!, field kinds
        // from FieldType (implemented only for types with a fixed C layout), and #[repr(C)] is checked.
        unsafe impl ::vf::schema::Schema for {name} {{
            fn type_desc() -> &'static ::vf::sys::VfTypeDesc {{
                {statics}
                static FIELDS: ::vf::schema::StaticFields<{n}> = ::vf::schema::StaticFields([{descs}]);
                static DESC: ::vf::schema::StaticTypeDesc = ::vf::schema::StaticTypeDesc(::vf::sys::VfTypeDesc {{
                    struct_size: ::core::mem::size_of::<::vf::sys::VfTypeDesc>() as u32,
                    name: ::vf::sys::VfStr::from_str(\"{type_name}\"),
                    version: 1,
                    size: ::core::mem::size_of::<{name}>() as u32,
                    align: ::core::mem::align_of::<{name}>() as u32,
                    flags: 0,
                    fields: FIELDS.0.as_ptr(),
                    field_count: {n},
                    doc: ::vf::sys::VfStr::from_str(\"{type_doc}\"),
                }});
                &DESC.0
            }}
        }}"
    )
}
