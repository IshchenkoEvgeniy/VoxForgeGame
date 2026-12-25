//! `cargo xtask package`: a folder that runs on the computer of a player
//! (docs/architecture/02-tech-stack.md, "Сборка для игроков"; ADR-092).
//!
//! The program is a copy of vfhost under the name of the game; `start.toml` next to it says what a
//! developer writes as arguments. Debug symbols stay out: they are kept beside for crash reports.

use super::*;

const CRT: [&str; 3] = ["vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll"];

fn io<T>(what: &Path, r: std::io::Result<T>) -> Result<T, String> {
    r.map_err(|e| format!("{}: {e}", what.display()))
}

fn copy(from: &Path, to: &Path) -> R {
    if let Some(dir) = to.parent() {
        io(dir, fs::create_dir_all(dir))?;
    }
    io(from, fs::copy(from, to)).map(|_| ())
}

fn copy_tree(from: &Path, to: &Path) -> R {
    let mut files = Vec::new();
    visit_files(from, &mut |f| files.push(f.to_path_buf()));
    for f in files {
        copy(&f, &to.join(f.strip_prefix(from).map_err(|e| e.to_string())?))?;
    }
    Ok(())
}

/// `key = "value"` of a file that the engine reads properly later.
fn text_value<'a>(text: &'a str, key: &str) -> Option<&'a str> {
    text.lines().find_map(|l| {
        let (k, v) = l.split_once('=')?;
        (k.trim() == key).then(|| v.trim().strip_prefix('"')?.split('"').next())?
    })
}

/// A program for the console opens one when it is double-clicked: this makes it a program with a window.
fn without_console(exe: &Path) -> R {
    let mut bytes = io(exe, fs::read(exe))?;
    let u32_at =
        |b: &[u8], at: usize| b.get(at..at + 4).map(|x| u32::from_le_bytes([x[0], x[1], x[2], x[3]]));
    let pe = u32_at(&bytes, 0x3C).ok_or("no program")? as usize;
    let subsystem = pe + 24 + 68; // the same place in 32 and 64 bit programs
    if bytes.get(pe..pe + 4) != Some(b"PE\0\0") || bytes.get(subsystem) != Some(&3) {
        return Err(format!("{} is no console program", exe.display()));
    }
    bytes[subsystem] = 2;
    io(exe, fs::write(exe, bytes))
}

/// The runtime of Visual C++ that programs may bring along.
fn crt_dir() -> Option<PathBuf> {
    let vswhere = PathBuf::from(env::var_os("ProgramFiles(x86)")?)
        .join("Microsoft Visual Studio/Installer/vswhere.exe");
    let out = Command::new(vswhere)
        .args(["-latest", "-prerelease", "-products", "*", "-property", "installationPath"])
        .output()
        .ok()?;
    let vs = PathBuf::from(String::from_utf8(out.stdout).ok()?.trim());
    let version =
        fs::read_to_string(vs.join("VC/Auxiliary/Build/Microsoft.VCRedistVersion.default.txt")).ok()?;
    let x64 = vs.join("VC/Redist/MSVC").join(version.trim()).join("x64");
    let dirs = fs::read_dir(x64).ok()?.flatten().map(|d| d.path());
    dirs.into_iter().find(|p| p.to_string_lossy().ends_with(".CRT"))
}

/// Licences of the libraries that are part of the program.
fn licences(to: &Path) -> Result<usize, String> {
    let deps = root().join("build/vs/_deps");
    let mut n = 0;
    for dir in io(&deps, fs::read_dir(&deps))?.flatten() {
        let name = dir.file_name().to_string_lossy().into_owned();
        // Tracy and slang are tools of the developer.
        let Some(lib) = name.strip_suffix("-src").filter(|l| !["tracy", "slang"].contains(l)) else {
            continue;
        };
        let Ok(files) = fs::read_dir(dir.path()) else { continue };
        for f in files.flatten() {
            let file = f.file_name().to_string_lossy().to_ascii_lowercase();
            if f.path().is_file() && ["license", "copying", "ftl", "ofl"].iter().any(|s| file.starts_with(s))
            {
                copy(&f.path(), &to.join(format!("{lib}-{file}")))?;
                n += 1;
            }
        }
    }
    let freetype = deps.join("freetype-src/docs/FTL.TXT");
    if freetype.is_file() {
        copy(&freetype, &to.join("freetype-ftl.txt"))?;
        n += 1;
    }
    Ok(n)
}

/// Files that name a folder of this computer.
fn leaks(dir: &Path) -> Result<Vec<String>, String> {
    let mut needles = vec![root().to_string_lossy().into_owned()];
    needles.extend(env::var("USERPROFILE"));
    let needles: Vec<Vec<u8>> = needles
        .iter()
        .flat_map(|s| [s.replace('/', "\\"), s.replace('\\', "/")])
        .map(|s| s.to_ascii_lowercase().into_bytes())
        .collect();
    let mut files = Vec::new();
    visit_files(dir, &mut |f| files.push(f.to_path_buf()));
    let mut found = Vec::new();
    for f in files {
        let bytes = io(&f, fs::read(&f))?.to_ascii_lowercase();
        let hit = needles.iter().any(|n| {
            let mut from = 0;
            while let Some(at) = bytes[from..].iter().position(|b| *b == n[0]) {
                if bytes[from + at..].starts_with(n) {
                    return true;
                }
                from += at + 1;
            }
            false
        });
        if hit {
            found.push(f.display().to_string());
        }
    }
    Ok(found)
}

pub fn package(o: &Opts) -> R {
    let project = o.game_dir.clone().unwrap_or_else(root);
    let about = project.join("vfpackage.toml");
    let text = io(&about, fs::read_to_string(&about))?;
    let title = text_value(&text, "title").ok_or(format!("{}: needs title = \"...\"", about.display()))?;
    if title.is_empty()
        || title.contains(['/', '\\', ':', '*', '?', '"', '<', '>', '|'])
        || title.starts_with('.')
    {
        return Err(format!("{}: the title names a folder: '{title}' cannot", about.display()));
    }

    // Paths of this computer do not belong into a program for others.
    let home = env::var("USERPROFILE").unwrap_or_default();
    let mut flags = env::var("RUSTFLAGS").unwrap_or_default();
    for (from, to) in
        [(home, "~"), (root().display().to_string(), "engine"), (project.display().to_string(), "game")]
    {
        if !from.is_empty() && !from.contains(' ') {
            flags += &format!(" --remap-path-prefix={from}={to}");
        }
    }
    build_cpp(Config::Release, Some("vfhost"))?;
    let dll = match &o.game_dir {
        Some(g) => {
            step(&format!("cargo build ({})", g.display()));
            let mut cmd = cargo_in(g);
            cmd.args(["build", "--release", "--workspace", "--exclude", "xtask"]);
            exec(cmd.env("RUSTFLAGS", format!("{flags} -Clink-arg=/PDBALTPATH:%_PDB%")), "cargo build")?;
            Some(game_dll(Config::Release, g)?)
        }
        None => None,
    };

    step("package");
    let out = root().join("target/package");
    let dir = out.join(title);
    let symbols = out.join(format!("{title}-symbols"));
    for d in [&dir, &symbols] {
        if d.exists() {
            io(d, fs::remove_dir_all(d))?; // only what this command has made
        }
    }
    let host = host_exe(Config::Release);
    let exe = dir.join(format!("{title}.exe"));
    copy(&host, &exe)?;
    without_console(&exe)?;
    copy(&host.with_file_name("vfengine.dll"), &dir.join("vfengine.dll"))?;
    copy(&host.with_file_name("vfengine.pdb"), &symbols.join("vfengine.pdb"))?;
    let mut start = format!("{}\n# Written by cargo xtask package\n", text.trim_end());
    if let Some(dll) = &dll {
        let name = dll.file_name().unwrap_or_default().to_string_lossy().into_owned();
        copy(dll, &dir.join(&name))?;
        let pdb = dll.with_extension("pdb");
        if pdb.is_file() {
            copy(&pdb, &symbols.join(pdb.file_name().unwrap_or_default()))?;
        }
        start += &format!("game = \"{name}\"\n");
    }
    let packs = content_packs(&if o.game_dir.is_some() { project.clone() } else { project.join("examples") });
    let mut names = Vec::new();
    for pack in &packs {
        let name = pack.file_name().unwrap_or_default().to_string_lossy().into_owned();
        copy_tree(pack, &dir.join("content").join(&name))?;
        names.push(format!("\"content/{name}\""));
    }
    start += &format!("content = [{}]\n", names.join(", "));
    io(&dir, fs::write(dir.join("start.toml"), start))?;
    let crt = crt_dir()
        .ok_or("the runtime of Visual C++ is not found (Visual Studio, component 'C++ redistributable')")?;
    for f in CRT {
        copy(&crt.join(f), &dir.join(f))?;
    }
    println!("{} packs, {} licences", packs.len(), licences(&dir.join("licenses"))?);
    let found = leaks(&dir)?;
    if !found.is_empty() {
        return Err(format!("these files name folders of this computer: {}", found.join(", ")));
    }

    step("trial run elsewhere");
    let trial = env::temp_dir().join(format!("vf-package-{}", std::process::id()));
    copy_tree(&dir, &trial.join("game"))?;
    let logs = trial.join("logs");
    let run = Command::new(trial.join("game").join(format!("{title}.exe")))
        .args(["--headless", "--fast", "--max-ticks", "90", "--log-dir"])
        .arg(&logs)
        .current_dir(&trial)
        .stdout(Stdio::null())
        .status();
    let log = read_log(&logs).unwrap_or_default();
    let ok = run.as_ref().is_ok_and(|s| s.success());
    let bad: Vec<&str> = log.lines().filter(|l| l.contains("\"level\":\"error\"")).collect();
    let _ = fs::remove_dir_all(&trial);
    if !ok || !bad.is_empty() {
        return Err(format!("the package does not run ({run:?}):\n{}", bad.join("\n")));
    }

    step("zip");
    let zip = out.join(format!("{title}.zip"));
    if zip.exists() {
        io(&zip, fs::remove_file(&zip))?;
    }
    // Windows brings bsdtar, which writes .zip; a tar of Git Bash would not.
    let tar =
        PathBuf::from(env::var_os("SystemRoot").unwrap_or("C:\\Windows".into())).join("System32/tar.exe");
    exec(Command::new(tar).current_dir(&out).args(["-a", "-c", "-f"]).arg(&zip).arg(title), "tar")?;
    let size = io(&zip, fs::metadata(&zip))?.len() / (1 << 20);
    println!(
        "{}\n{} ({size} MB)\nsymbols for crash reports: {}",
        dir.display(),
        zip.display(),
        symbols.display()
    );
    Ok(())
}
