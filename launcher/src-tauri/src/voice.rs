// SPDX-License-Identifier: GPL-3.0-or-later
//! Party voice subtitle packs: plain JSON texts the player imports into <run folder>/voice_subtitles/<language>.json, where the
//! runtime reads them (xc1de/src/voice). The project ships none.

use serde::Serialize;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use tauri::AppHandle;
use tauri_plugin_dialog::DialogExt;

/// The packs' folder, in the run folder (as in the Xenoblade Chronicles 2 recomp).
const PACKS: &str = "voice_subtitles";

#[derive(Serialize, Clone)]
pub struct Pack {
    /// The file name without .json, which is also the value of [xc1de] voice_lang.
    stem: String,
    /// The pack's own meta.display_name, when it has one.
    label: Option<String>,
}

#[derive(Serialize, Clone)]
pub struct PacksStatus {
    dir: String,
    packs: Vec<Pack>,
}

#[derive(Serialize, Clone)]
pub struct ImportResult {
    installed: Vec<String>,
    status: PacksStatus,
}

fn parse(bytes: &[u8]) -> Option<serde_json::Value> {
    serde_json::from_slice(bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(bytes)).ok()
}

fn is_json(p: &Path) -> bool {
    p.is_file() && p.extension().and_then(|e| e.to_str()).is_some_and(|e| e.eq_ignore_ascii_case("json"))
}

fn list(dir: &Path) -> PacksStatus {
    let files = fs::read_dir(dir).into_iter().flatten().flatten().map(|e| e.path()).filter(|p| is_json(p));
    let mut packs: Vec<Pack> = files
        .filter_map(|p| {
            let stem = p.file_stem()?.to_str()?.trim().to_string();
            let root = parse(&fs::read(&p).ok()?)?;
            let name = root.get("meta").and_then(|m| m.get("display_name")).and_then(|n| n.as_str()).unwrap_or("").trim();
            let label = (!name.is_empty()).then(|| name.chars().take(64).collect());
            (!stem.is_empty()).then_some(Pack { stem, label })
        })
        .collect();
    packs.sort_by(|a, b| a.stem.cmp(&b.stem));
    PacksStatus { dir: crate::dump::fwd(dir), packs }
}

/// The game's voice names: pcCC_KK_NN, digits only.
fn is_voice_event(k: &str) -> bool {
    k.len() == 10 && k.bytes().enumerate().all(|(i, b)| match i {
        0 => b == b'p',
        1 => b == b'c',
        4 | 7 => b == b'_',
        _ => b.is_ascii_digit(),
    })
}

enum Check {
    Installed(String),
    /// A subtitle pack, but without a single voice of this game (a Xenoblade Chronicles 2 pack has the same file names).
    OtherGame,
    NotAPack,
}

fn install_json(src: &Path, dst_dir: &Path) -> Result<Check, String> {
    let raw = src.file_stem().and_then(|s| s.to_str()).unwrap_or("").trim().to_ascii_lowercase();
    let stem: String = raw.chars().filter(|c| c.is_ascii_alphanumeric() || *c == '_' || *c == '-').collect();
    if stem.is_empty() || stem.len() > 32 {
        return Ok(Check::NotAPack);
    }
    let bytes = fs::read(src).map_err(|e| format!("cannot read {}: {e}", src.display()))?;
    let root = parse(&bytes);
    let Some(cues) = root.as_ref().and_then(|r| r.get("cues")).and_then(|c| c.as_object()).filter(|c| !c.is_empty()) else {
        return Ok(Check::NotAPack);
    };
    if !cues.keys().any(|k| is_voice_event(k)) {
        return Ok(Check::OtherGame);
    }
    fs::create_dir_all(dst_dir).map_err(|e| format!("cannot create {}: {e}", dst_dir.display()))?;
    let dest = dst_dir.join(format!("{stem}.json"));
    // the pack it replaces may hold the player's own corrections: keep it beside the new one
    if let Ok(old) = fs::read(&dest) {
        if old != bytes {
            let bak = dst_dir.join(format!("{stem}.json.bak"));
            fs::write(&bak, &old).map_err(|e| format!("cannot write {}: {e}", bak.display()))?;
        }
    }
    // written beside it first: the game may be reading the pack
    let tmp = dst_dir.join(format!("{stem}.json.new"));
    fs::write(&tmp, &bytes).and_then(|_| fs::rename(&tmp, &dest)).map_err(|e| format!("cannot write {}: {e}", dest.display()))?;
    Ok(Check::Installed(stem))
}

/// Unpacks the .json files of a zip with the system's own tool (Windows' tar.exe reads zip and refuses paths that leave the folder).
fn unzip_json(zip: &Path, to: &Path) -> Result<(), String> {
    let mut c = if cfg!(windows) {
        let root = std::env::var_os("SystemRoot").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("C:/Windows"));
        let mut c = Command::new(root.join("System32").join("tar.exe"));
        c.arg("-xf").arg(zip).args(["--include", "*.json", "-C"]).arg(to);
        c
    } else {
        let mut c = Command::new("unzip");
        c.arg("-qq").arg(zip).arg("*.json").arg("-d").arg(to);
        c
    };
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    let out = c.stdin(Stdio::null()).output().map_err(|e| format!("cannot open the zip file: {e}"))?;
    // a zip without any .json also ends in an error on some systems: the caller then finds nothing to install
    if !out.status.success() && fs::read_dir(to).is_ok_and(|mut d| d.next().is_none()) && !String::from_utf8_lossy(&out.stderr).contains("Not found") {
        return Err("This zip file could not be opened.".into());
    }
    Ok(())
}

fn json_under(dir: &Path, depth: usize, out: &mut Vec<PathBuf>) {
    for p in fs::read_dir(dir).into_iter().flatten().flatten().map(|e| e.path()) {
        if p.is_dir() && depth > 0 {
            json_under(&p, depth - 1, out);
        } else if is_json(&p) {
            out.push(p);
        }
    }
}

fn import(src: &Path, dst_dir: &Path) -> Result<Vec<String>, String> {
    if !src.is_file() {
        return Err(format!("File not found: {}", src.display()));
    }
    let ext = src.extension().and_then(|s| s.to_str()).unwrap_or("").to_ascii_lowercase();
    let mut tmp = None;
    let mut files = Vec::new();
    match ext.as_str() {
        "json" => files.push(src.to_path_buf()),
        "zip" => {
            let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0);
            let dir = std::env::temp_dir().join(format!("xc1de-voice-import-{}-{stamp}", std::process::id()));
            fs::create_dir_all(&dir).map_err(|e| format!("cannot create a temporary folder: {e}"))?;
            if let Err(e) = unzip_json(src, &dir) {
                let _ = fs::remove_dir_all(&dir);
                return Err(e);
            }
            json_under(&dir, 4, &mut files);
            files.sort();
            tmp = Some(dir);
        }
        _ => return Err("Unsupported file type. Select a .zip or .json voice subtitle pack.".into()),
    }
    let (mut installed, mut other_game, mut failed) = (Vec::new(), false, None);
    for f in &files {
        match install_json(f, dst_dir) {
            Ok(Check::Installed(stem)) => installed.push(stem),
            Ok(Check::OtherGame) => other_game = true,
            Ok(Check::NotAPack) => {}
            Err(e) => failed = Some(e),
        }
    }
    if let Some(dir) = tmp {
        let _ = fs::remove_dir_all(&dir);
    }
    if let Some(e) = failed {
        return Err(e);
    }
    installed.sort();
    installed.dedup();
    match (installed.is_empty(), other_game) {
        (false, _) => Ok(installed),
        (true, true) => Err("This subtitle pack is for another game (Xenoblade Chronicles 2?). Nothing was changed.".into()),
        (true, false) => Err("No valid voice subtitle JSON files (with a non-empty 'cues' table) were found.".into()),
    }
}

fn packs_dir(app: &AppHandle) -> Result<PathBuf, String> {
    let cfg = crate::load_config(app);
    Ok(crate::game_dir_of(&cfg, &crate::need_repo(&cfg)?).join(PACKS))
}

#[tauri::command]
pub fn voice_subtitles_status(app: AppHandle) -> Result<PacksStatus, String> {
    Ok(list(&packs_dir(&app)?))
}

#[tauri::command]
pub async fn pick_voice_subtitle_file(app: AppHandle, title: String) -> Option<String> {
    let dlg = app.dialog().file().set_title(title).add_filter("Voice Subtitle Pack (.zip, .json)", &["zip", "json"]);
    dlg.blocking_pick_file().and_then(|p| p.into_path().ok()).map(|p| crate::dump::fwd(&p))
}

#[tauri::command]
pub async fn import_voice_subtitles(app: AppHandle, path: String) -> Result<ImportResult, String> {
    let dir = packs_dir(&app)?;
    let installed = import(Path::new(path.trim()), &dir)?;
    Ok(ImportResult { installed, status: list(&dir) })
}

#[tauri::command]
pub fn open_voice_subtitles_dir(app: AppHandle) -> Result<(), String> {
    let dir = packs_dir(&app)?;
    fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    crate::play::open_with_shell(&dir)
}

#[cfg(test)]
mod tests {
    use super::*;

    const GOOD: &str = r#"{"meta":{"display_name":"Français"},"speakers":{},"cues":{"pc01_06_05":{"text_full":"A"}}}"#;

    fn scratch(name: &str) -> PathBuf {
        let root = std::env::temp_dir().join(format!("xc1de-voice-{}-{name}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("in/voice_subtitles")).unwrap();
        root
    }

    #[test]
    fn a_json_pack_is_checked_and_installed() {
        let root = scratch("json");
        let (src, dst) = (root.join("in"), root.join("out"));
        fs::write(src.join("FR.json"), format!("\u{feff}{GOOD}")).unwrap();
        fs::write(src.join("de.json"), r#"{"cues":{"voice_01010101_Play":{"text_full":"XC2"}}}"#).unwrap();
        fs::write(src.join("other.json"), r#"{"hello":"world"}"#).unwrap();
        fs::write(src.join("notes.txt"), "x").unwrap();
        assert!(list(&dst).packs.is_empty());
        assert_eq!(import(&src.join("FR.json"), &dst).unwrap(), ["fr"]);
        assert!(import(&src.join("de.json"), &dst).unwrap_err().contains("another game"));
        assert!(import(&src.join("other.json"), &dst).is_err());
        assert!(import(&src.join("notes.txt"), &dst).is_err());
        assert!(import(&src.join("missing.json"), &dst).is_err());
        let st = list(&dst);
        assert_eq!((st.packs.len(), st.packs[0].stem.as_str(), st.packs[0].label.as_deref()), (1, "fr", Some("Français")));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn the_replaced_pack_is_kept() {
        let root = scratch("bak");
        let (src, dst) = (root.join("in/fr.json"), root.join("out"));
        fs::write(&src, GOOD).unwrap();
        import(&src, &dst).unwrap();
        import(&src, &dst).unwrap();
        assert!(!dst.join("fr.json.bak").exists());
        fs::write(&src, GOOD.replace("\"A\"", "\"B\"")).unwrap();
        import(&src, &dst).unwrap();
        assert_eq!(fs::read_to_string(dst.join("fr.json.bak")).unwrap(), GOOD);
        assert!(fs::read_to_string(dst.join("fr.json")).unwrap().contains("\"B\""));
        assert_eq!(list(&dst).packs.len(), 1);
        let _ = fs::remove_dir_all(&root);
    }

    #[cfg(windows)]
    #[test]
    fn a_zip_pack_is_installed_from_its_root_or_a_folder() {
        let root = scratch("zip");
        let (src, dst) = (root.join("in"), root.join("out"));
        fs::write(src.join("fr.json"), GOOD).unwrap();
        fs::write(src.join("voice_subtitles/en.json"), GOOD).unwrap();
        fs::write(src.join("README.txt"), "x").unwrap();
        let tar = |zip: &str, what: &[&str]| {
            let exe = PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("System32/tar.exe");
            assert!(Command::new(exe).args(["-a", "-cf"]).arg(root.join(zip)).arg("-C").arg(&src).args(what).status().unwrap().success());
        };
        tar("pack é.zip", &["fr.json", "README.txt", "voice_subtitles"]);
        tar("empty.zip", &["README.txt"]);
        fs::write(root.join("broken.zip"), "not a zip").unwrap();
        assert_eq!(import(&root.join("pack é.zip"), &dst).unwrap(), ["en", "fr"]);
        assert!(import(&root.join("empty.zip"), &dst).unwrap_err().contains("No valid"));
        assert!(import(&root.join("broken.zip"), &dst).is_err());
        assert_eq!(fs::read_dir(&dst).unwrap().count(), 2);
        let _ = fs::remove_dir_all(&root);
    }
}
