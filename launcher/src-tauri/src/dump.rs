// SPDX-License-Identifier: GPL-3.0-or-later
//! Checks the player's own game files. Read-only: nothing here writes to them.
//!
//! The layout is the one the .nup unpack makes (nup.rs): a folder with `exefs/` (the NS2 ExeFS: main, sdk, subsdk0-3, rtld,
//! decrypted) and `romfs/` (the game data), or the same two folders in a `base/` subfolder. The add-on content the game requires
//! sits in `dlc/<16-hex-digit title id>/romfs` of that folder (0100FF500E34B001): without it the game stops at its first
//! `aoc1:` access, so a dump that lacks it is not accepted. The runtime is pointed at the `dlc/` folder ([aoc] dir).

use serde::Serialize;
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};

pub const EXEFS_FILES: [&str; 7] = ["main", "sdk", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "rtld"];
/// Title id of the add-on content package the game requires (mounted as aoc1).
pub const REQUIRED_ADDON: &str = "0100FF500E34B001";
/// Build id of `main` in the NS2 ExeFS this recomp lifts (xc1de/recomp/xc1de/config.py), used when the config is not shipped.
const MAIN_BUILD_ID: &str = "BB7B2F62784F5FAA1282AA5F5C61EF168763DCD7";
const VERSION_LABEL: &str = "NS2 Edition 2.0.0";

#[derive(Serialize, Clone)]
pub struct Check {
    pub label: String,
    pub ok: bool,
}

#[derive(Serialize, Clone)]
pub struct Candidate {
    /// "folder" (exefs/ and romfs/ in the picked folder) or "base" (in its base/ subfolder)
    pub kind: String,
    pub path: String,
    pub exefs: String,
    pub romfs: String,
    pub ok: bool,
    pub checks: Vec<Check>,
}

#[derive(Serialize, Clone)]
pub struct DumpReport {
    pub path: String,
    pub exists: bool,
    pub errors: Vec<String>,
    pub candidates: Vec<Candidate>,
    pub chosen: Option<Candidate>,
    /// the folder holding the add-ons (`dlc/`, or the picked folder itself), when it holds at least one
    pub dlc_dir: Option<String>,
    /// title ids of the add-ons found there (upper-case hex), sorted
    pub dlc: Vec<String>,
}

pub fn fwd(p: &Path) -> String {
    p.to_string_lossy().replace('\\', "/")
}

/// A path as xc1de_boot.exe sees it. On Windows that is the path itself. On Linux it runs under Wine/Proton, where the host's `/`
/// is drive Z: (every Wine and Proton prefix maps it), so an absolute path becomes `Z:/...`; a relative one stays as it is.
pub fn game_path(p: &Path) -> String {
    let s = fwd(p);
    if cfg!(windows) || !s.starts_with('/') {
        s
    } else {
        format!("Z:{s}")
    }
}

/// The build of main this recomp supports: `build_id = '<40 hex>'` in xc1de/recomp/xc1de/config.py of a checkout, else the one
/// built in (a release package ships no config.py). Returns (build id, label).
pub fn supported_builds(repo: &Path) -> Vec<(String, String)> {
    let text = fs::read_to_string(repo.join("xc1de").join("recomp").join("xc1de").join("config.py")).unwrap_or_default();
    let mut out = Vec::new();
    for line in text.lines() {
        let Some(rest) = line.trim().strip_prefix("build_id =") else { continue };
        let Some(open) = rest.find('\'') else { continue };
        let tail = &rest[open + 1..];
        let Some(close) = tail.find('\'') else { continue };
        let id = &tail[..close];
        if id.len() == 40 && id.chars().all(|c| c.is_ascii_hexdigit()) {
            out.push((id.to_uppercase(), VERSION_LABEL.to_string()));
        }
    }
    if out.is_empty() {
        out.push((MAIN_BUILD_ID.to_string(), VERSION_LABEL.to_string()));
    }
    out
}

/// Build id of an NSO (20 bytes at 0x40), upper-case hex; None if the file is missing, short or not a decrypted NSO.
fn build_id(main: &Path) -> Option<String> {
    let mut h = [0u8; 0x54];
    fs::File::open(main).ok()?.read_exact(&mut h).ok()?;
    if &h[..4] != b"NSO0" {
        return None;
    }
    Some(h[0x40..0x54].iter().map(|b| format!("{:02X}", b)).collect())
}

fn dir_has_entries(p: &Path) -> bool {
    fs::read_dir(p).map(|mut rd| rd.next().is_some()).unwrap_or(false)
}

fn check_candidate(kind: &str, dir: &Path, root_romfs: Option<&Path>, dlc: &[String], builds: &[(String, String)]) -> Candidate {
    let exefs = dir.join("exefs");
    let romfs = if dir.join("romfs").is_dir() { dir.join("romfs") } else { root_romfs.map(|r| r.to_path_buf()).unwrap_or_else(|| dir.join("romfs")) };
    let mut checks: Vec<Check> = EXEFS_FILES.iter().map(|f| Check { label: format!("exefs/{f}"), ok: exefs.join(f).is_file() }).collect();
    checks.push(Check { label: "romfs/".into(), ok: romfs.is_dir() && dir_has_entries(&romfs) });
    if exefs.join("main").is_file() {
        let id = build_id(&exefs.join("main"));
        checks.push(Check { label: "exefs/main is decrypted".into(), ok: id.is_some() });
        if let Some(id) = id {
            if !builds.is_empty() {
                let want = builds.iter().map(|(_, v)| v.as_str()).collect::<Vec<_>>().join(" or ");
                checks.push(Check { label: format!("supported version ({want})"), ok: builds.iter().any(|(b, _)| *b == id) });
            }
        }
    }
    checks.push(Check { label: format!("add-on content {REQUIRED_ADDON}"), ok: dlc.iter().any(|d| d.eq_ignore_ascii_case(REQUIRED_ADDON)) });
    let ok = checks.iter().all(|c| c.ok);
    Candidate { kind: kind.into(), path: fwd(dir), exefs: fwd(&exefs), romfs: fwd(&romfs), ok, checks }
}

fn is_title_id(s: &str) -> bool {
    s.len() == 16 && s.chars().all(|c| c.is_ascii_hexdigit())
}

/// Locates the `romfs/` directory inside a title-ID folder: `<id>/romfs`, else the shallowest `romfs/` below it (a raw dump
/// nests it as `<id>/0/.../romfs`). Never descends into any `romfs/` directory itself.
pub fn find_addon_romfs(addon: &Path) -> Option<PathBuf> {
    let direct = addon.join("romfs");
    if direct.is_dir() {
        return Some(direct);
    }
    let mut stack: Vec<(PathBuf, usize)> = vec![(addon.to_path_buf(), 0)];
    let mut best: Option<(PathBuf, usize)> = None;
    while let Some((dir, depth)) = stack.pop() {
        if depth >= 6 {
            continue;
        }
        let Ok(rd) = fs::read_dir(&dir) else { continue };
        for e in rd.flatten() {
            let p = e.path();
            if !p.is_dir() {
                continue;
            }
            let name = e.file_name().to_string_lossy().to_string();
            if name.eq_ignore_ascii_case("romfs") {
                if best.as_ref().map_or(true, |(_, d)| depth + 1 < *d) {
                    best = Some((p, depth + 1));
                }
            } else if !name.eq_ignore_ascii_case("exefs") {
                stack.push((p, depth + 1));
            }
        }
    }
    best.map(|(p, _)| p)
}

/// The add-ons in `dlc`: folders named by a title id that hold a `romfs/`. Upper-case ids, sorted.
pub fn scan_dlc(dlc: &Path) -> Vec<String> {
    let mut out: Vec<String> = fs::read_dir(dlc)
        .map(|rd| {
            rd.filter_map(|e| e.ok())
                .filter(|e| e.path().is_dir())
                .filter_map(|e| {
                    let name = e.file_name().to_string_lossy().to_string();
                    (is_title_id(&name) && find_addon_romfs(&e.path()).is_some()).then(|| name.to_uppercase())
                })
                .collect()
        })
        .unwrap_or_default();
    out.sort();
    out
}

pub fn scan(path: &str, builds: &[(String, String)]) -> DumpReport {
    let root = PathBuf::from(path.trim());
    let mut report =
        DumpReport { path: fwd(&root), exists: root.is_dir(), errors: vec![], candidates: vec![], chosen: None, dlc_dir: None, dlc: vec![] };
    if path.trim().is_empty() {
        report.errors.push("No folder chosen yet.".into());
        return report;
    }
    if !report.exists {
        report.errors.push("That folder does not exist or cannot be read.".into());
        return report;
    }
    let dlc_sub = root.join("dlc");
    report.dlc = scan_dlc(&dlc_sub);
    if !report.dlc.is_empty() {
        report.dlc_dir = Some(fwd(&dlc_sub));
    } else {
        let root_dlc = scan_dlc(&root);
        if !root_dlc.is_empty() {
            report.dlc = root_dlc;
            report.dlc_dir = Some(fwd(&root));
        }
    }
    let root_romfs = root.join("romfs").is_dir().then(|| root.join("romfs"));
    if root.join("exefs").is_dir() {
        report.candidates.push(check_candidate("folder", &root, root_romfs.as_deref(), &report.dlc, builds));
    }
    if root.join("base").join("exefs").is_dir() {
        report.candidates.push(check_candidate("base", &root.join("base"), root_romfs.as_deref(), &report.dlc, builds));
    }
    if report.candidates.is_empty() {
        report.errors.push("This folder has no exefs/ folder. Pick the folder your .nup was unpacked into (it holds exefs/, romfs/ and dlc/), or use the .nup button.".into());
        return report;
    }
    report.chosen = report.candidates.iter().find(|c| c.ok).cloned();
    if report.chosen.is_none() {
        let failed = |prefix: &str| report.candidates.iter().any(|c| c.checks.iter().any(|k| k.label.starts_with(prefix) && !k.ok));
        let wrong = failed("supported version");
        let no_addon = failed("add-on content");
        report.errors.push(if wrong {
            "These game files are a different version from the one this recomp supports (Xenoblade Chronicles: Definitive Edition, Nintendo Switch 2 Edition 2.0.0).".into()
        } else if no_addon && !failed("exefs/") && !failed("romfs/") {
            format!("The add-on content {REQUIRED_ADDON} is missing. The game cannot run without it: use the complete .nup.")
        } else {
            "No usable game files found. The folder needs exefs/ (main, sdk, subsdk0, subsdk1, subsdk2, subsdk3, rtld, decrypted), romfs/ and the add-on content in dlc/.".into()
        });
    }
    report
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmpdir(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("xc1de_dump_{name}_{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    fn hex_bytes(s: &str) -> Vec<u8> {
        (0..s.len() / 2).map(|i| u8::from_str_radix(&s[i * 2..i * 2 + 2], 16).unwrap()).collect()
    }

    fn nso_main() -> Vec<u8> {
        let mut h = vec![0u8; 0x60];
        h[..4].copy_from_slice(b"NSO0");
        h[0x40..0x54].copy_from_slice(&hex_bytes(MAIN_BUILD_ID));
        h
    }

    #[test]
    fn game_paths_for_wine() {
        assert_eq!(game_path(Path::new("save")), "save");
        if cfg!(windows) {
            assert_eq!(game_path(Path::new(r"C:\games\xc1de\exefs")), "C:/games/xc1de/exefs");
        } else {
            assert_eq!(game_path(Path::new("/home/deck/xc1de/exefs")), "Z:/home/deck/xc1de/exefs");
        }
    }

    #[test]
    fn build_id_of_an_nso_header() {
        let dir = tmpdir("bid");
        let mut h = nso_main();
        fs::write(dir.join("main"), &h).unwrap();
        assert_eq!(build_id(&dir.join("main")).unwrap(), MAIN_BUILD_ID);
        h[0] = b'X';
        fs::write(dir.join("main"), &h).unwrap();
        assert_eq!(build_id(&dir.join("main")), None);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn dlc_folders_need_a_title_id_and_a_romfs() {
        let dir = tmpdir("dlc");
        fs::create_dir_all(dir.join("0100FF500E34B001").join("romfs")).unwrap();
        fs::create_dir_all(dir.join("0100ff500e34b002").join("0").join("romfs")).unwrap();
        fs::create_dir_all(dir.join("0100FF500E34B003")).unwrap();
        fs::create_dir_all(dir.join("notes").join("romfs")).unwrap();
        assert_eq!(scan_dlc(&dir), vec!["0100FF500E34B001".to_string(), "0100FF500E34B002".to_string()]);
        assert!(scan_dlc(&dir.join("missing")).is_empty());
        let _ = fs::remove_dir_all(&dir);
    }

    fn put_dump(dir: &Path, addon: bool) {
        fs::create_dir_all(dir.join("exefs")).unwrap();
        for f in EXEFS_FILES {
            fs::write(dir.join("exefs").join(f), if f == "main" { nso_main() } else { b"NSO0".to_vec() }).unwrap();
        }
        fs::create_dir_all(dir.join("romfs").join("sound")).unwrap();
        if addon {
            fs::create_dir_all(dir.join("dlc").join(REQUIRED_ADDON).join("romfs")).unwrap();
        }
    }

    #[test]
    fn an_unpacked_nup_is_accepted_and_needs_its_add_on() {
        let dir = tmpdir("scan");
        put_dump(&dir, true);
        let builds = vec![(MAIN_BUILD_ID.to_string(), VERSION_LABEL.to_string())];
        let report = scan(&dir.to_string_lossy(), &builds);
        let chosen = report.chosen.expect("a complete unpack is accepted");
        assert_eq!(chosen.romfs, fwd(&dir.join("romfs")));
        assert_eq!(report.dlc, vec![REQUIRED_ADDON.to_string()]);
        assert_eq!(report.dlc_dir.as_deref(), Some(fwd(&dir.join("dlc")).as_str()));

        fs::remove_dir_all(dir.join("dlc")).unwrap();
        let report = scan(&dir.to_string_lossy(), &builds);
        assert!(report.chosen.is_none());
        assert!(report.errors[0].contains(REQUIRED_ADDON), "{:?}", report.errors);

        let other = vec![("00".repeat(20), "x".to_string())];
        put_dump(&dir, true);
        assert!(scan(&dir.to_string_lossy(), &other).chosen.is_none());
        let _ = fs::remove_dir_all(&dir);
    }
}
