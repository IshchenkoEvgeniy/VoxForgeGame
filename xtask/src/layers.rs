//! `cargo xtask check-layers`: a module of engine/src includes only modules of lower layers
//! (docs/architecture/01-overview.md). What the engine does otherwise is listed here with its reason;
//! a new line in `ALLOWED` is a decision about the architecture, not a way to make the check pass.

use std::collections::BTreeSet;
use std::fs;
use std::path::Path;

const LAYERS: [&[&str]; 7] = [
    &["core"],
    &["jobs", "platform", "reflect"],
    &[
        "world", "ecs", "mesh", "assets", "voxel", "model", "blocks", "plan", "wiki", "board", "stages",
        "launcher",
    ],
    &["render", "physics", "nav", "sim", "audio", "ui", "worldgen", "entity", "save", "net"],
    &["command", "rpc"],
    &["app", "editor"],
    &["api"],
];

/// (from, to, why)
const ALLOWED: &[(&str, &str, &str)] = &[
    ("command", "app", "built-in commands act on the whole engine (VfEngine)"),
    ("command", "editor", "view.screenshot takes the window of the editor"),
    ("command", "api", "commands of a game are called through the C tables"),
    ("rpc", "command", "the server runs commands"),
    ("rpc", "app", "requests are answered on the main thread of the engine"),
    ("rpc", "api", "names of the VF_ERR codes"),
    ("app", "api", "the module of the game gets the C tables"),
    ("app", "editor", "the main loop shows the editor"),
    ("editor", "app", "the editor is a view of the engine"),
    ("ui", "render", "screens draw through the renderer"),
    ("world", "voxel", "chunks are made of bricks"),
    ("model", "voxel", "parts are made of bricks"),
    ("model", "mesh", "export of a mesh"),
    ("mesh", "voxel", "meshes are built from bricks"),
    ("blocks", "voxel", "shapes are voxels"),
    ("blocks", "model", "a block looks like a model"),
    ("blocks", "world", "blocks are voxel types"),
    ("plan", "blocks", "helpers for TOML files"),
    ("wiki", "blocks", "helpers for TOML files"),
    ("launcher", "blocks", "helpers for TOML files"),
    ("board", "blocks", "helpers for TOML files"),
    ("board", "wiki", "names and links come from the encyclopedia"),
    ("stages", "blocks", "helpers for TOML files"),
    ("stages", "wiki", "things and recipes come from the encyclopedia"),
    ("stages", "board", "quests are rows of a board"),
    ("launcher", "plan", "helpers for TOML files"),
];

fn layer(module: &str) -> Option<usize> {
    LAYERS.iter().position(|l| l.contains(&module))
}

/// The module of `#include "module/file.h"`.
fn included_module(line: &str) -> Option<&str> {
    let rest = line.trim_start().strip_prefix('#')?.trim_start().strip_prefix("include")?;
    let path = rest.trim_start().strip_prefix('"')?.split('"').next()?;
    path.split_once('/').map(|(module, _)| module)
}

/// Why `from` must not include `to`; None: it may.
fn problem(from: &str, to: &str) -> Option<String> {
    let (a, b) = (layer(from)?, layer(to)?);
    if from == to || b < a || ALLOWED.iter().any(|(f, t, _)| (*f, *t) == (from, to)) {
        return None;
    }
    Some(format!("{from} (L{a}) must not include {to} (L{b})"))
}

pub fn check(src: &Path) -> Result<(), String> {
    let (mut problems, mut used, mut files) = (Vec::new(), BTreeSet::new(), 0);
    for dir in fs::read_dir(src).map_err(|e| format!("{}: {e}", src.display()))?.flatten() {
        if !dir.path().is_dir() {
            continue;
        }
        let module = dir.file_name().to_string_lossy().into_owned();
        if layer(&module).is_none() {
            problems
                .push(format!("module {module} has no layer: add it to xtask/src/layers.rs and chapter 01"));
        }
        super::visit_files(&dir.path(), &mut |file| {
            let Ok(text) = fs::read_to_string(file) else { return };
            files += 1;
            for (i, line) in text.lines().enumerate() {
                let Some(to) = included_module(line) else { continue };
                used.insert((module.clone(), to.to_owned()));
                if let Some(p) = problem(&module, to) {
                    problems.push(format!("{}:{}: {p}", file.display(), i + 1));
                }
            }
        });
    }
    for (from, to, _) in ALLOWED {
        if !used.contains(&((*from).to_owned(), (*to).to_owned())) {
            problems.push(format!("nobody needs the exception {from} -> {to} any more: remove it"));
        }
    }
    if files == 0 {
        return Err(format!("no sources in {}", src.display()));
    }
    if !problems.is_empty() {
        return Err(format!("layers (docs/architecture/01-overview.md):\n  {}", problems.join("\n  ")));
    }
    println!("OK: {files} files, {} exceptions", ALLOWED.len());
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_lower_layers() {
        assert_eq!(included_module("  #include \"world/light.h\"  // why"), Some("world"));
        assert_eq!(included_module("#include <vector>"), None);
        assert_eq!(included_module("#include \"local.h\""), None);
        assert!(problem("render", "world").is_none());
        assert!(problem("render", "render").is_none());
        assert!(problem("world", "render").is_some());
        assert!(problem("physics", "nav").is_some());
        assert!(problem("command", "app").is_none());
    }
}
