//! Radio Iran FM for the Xbox Series GTA VI build 1.0.2.1 under ViceHook.
//! Based on Cosatal's Own Radio, under GPL-3.0-or-later.

#![allow(non_snake_case)]

mod hook;
mod media;
mod mem;

use std::ffi::{c_void, CString};
use std::io::Write;
use std::os::windows::ffi::OsStringExt;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;
use std::ptr::null_mut;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering::Relaxed};
use std::sync::OnceLock;
use windows_sys::Win32::Foundation::{
    CloseHandle, GetLastError, BOOL, ERROR_ALREADY_EXISTS, HMODULE, TRUE,
};
use windows_sys::Win32::System::Diagnostics::Debug::ReadProcessMemory;
use windows_sys::Win32::System::LibraryLoader::{
    GetModuleFileNameW, GetModuleHandleExW, GetModuleHandleW, GetProcAddress,
    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, GET_MODULE_HANDLE_EX_FLAG_PIN,
};
use windows_sys::Win32::System::SystemServices::DLL_PROCESS_ATTACH;
use windows_sys::Win32::System::Threading::{CreateMutexW, GetCurrentProcess, GetCurrentProcessId};

const GAME_MACHINE: u16 = 0x8664;
const GAME_TIMESTAMP: u32 = 0x6AF7_83D4;
const GAME_SIZE_OF_IMAGE: u32 = 0x0B06_D000;
const PLAYER_PED_ID: u64 = 0x6471_F11F_F69D_8A77;
const IS_PED_IN_ANY_VEHICLE: u64 = 0xE2DA_35F4_6685_4298;
const GET_VEHICLE_PED_IS_IN: u64 = 0xE5D1_5782_9F6B_52FE;
const GET_PLAYER_RADIO_STATION_HASH: u64 = 0x0329_D4DB_2FC4_C2D5;
const GET_ENTITY_RADIO_IS_ON: u64 = 0x2D6C_7D8A_7350_6B74;

static DATA: OnceLock<PathBuf> = OnceLock::new();
static BASE: AtomicUsize = AtomicUsize::new(0);
static API: OnceLock<ViceHook> = OnceLock::new();

struct ViceHook {
    game_base: unsafe extern "C" fn() -> usize,
    script_wait: unsafe extern "C" fn(u32),
    native_exists: unsafe extern "C" fn(u64) -> BOOL,
    native_init: unsafe extern "C" fn(u64),
    native_push: unsafe extern "C" fn(u64),
    native_call: unsafe extern "C" fn() -> *const u64,
    notify: Option<unsafe extern "C" fn(*const i8)>,
}

macro_rules! symbol {
    ($module:expr, $name:literal, $signature:ty) => {{
        let Some(address) = GetProcAddress($module, concat!($name, "\0").as_ptr()) else {
            return TRUE;
        };
        std::mem::transmute::<_, $signature>(address)
    }};
}

#[no_mangle]
pub unsafe extern "system" fn DllMain(module: HMODULE, reason: u32, _: *mut c_void) -> BOOL {
    if reason == DLL_PROCESS_ATTACH {
        guard_callback("loader", || attach(module)).unwrap_or(TRUE)
    } else {
        TRUE
    }
}

unsafe fn attach(module: HMODULE) -> BOOL {
    let hook_name: Vec<u16> = "ViceHook.dll".encode_utf16().chain([0]).collect();
    let host = GetModuleHandleW(hook_name.as_ptr());
    if host.is_null() {
        return TRUE;
    }
    let register = symbol!(
        host,
        "scriptRegister",
        unsafe extern "C" fn(HMODULE, extern "C" fn())
    );
    let api = ViceHook {
        game_base: symbol!(host, "getGameBase", unsafe extern "C" fn() -> usize),
        script_wait: symbol!(host, "scriptWait", unsafe extern "C" fn(u32)),
        native_exists: symbol!(host, "nativeExists", unsafe extern "C" fn(u64) -> BOOL),
        native_init: symbol!(host, "nativeInit", unsafe extern "C" fn(u64)),
        native_push: symbol!(host, "nativePush64", unsafe extern "C" fn(u64)),
        native_call: symbol!(host, "nativeCall", unsafe extern "C" fn() -> *const u64),
        notify: GetProcAddress(host, c"showNotification".as_ptr().cast())
            .map(|symbol| std::mem::transmute::<_, unsafe extern "C" fn(*const i8)>(symbol)),
    };
    let mut filename = vec![0u16; 32768];
    let count = GetModuleFileNameW(host, filename.as_mut_ptr(), filename.len() as u32) as usize;
    if count == 0 || count == filename.len() {
        return TRUE;
    }
    let mut data = PathBuf::from(std::ffi::OsString::from_wide(&filename[..count]));
    data.set_file_name("RadioIranFM");

    // ViceHook can load each generation from a different shadow path.
    let lock_name: Vec<u16> = format!("Local\\RadioIranFM-{}", GetCurrentProcessId())
        .encode_utf16()
        .chain([0])
        .collect();
    let lock = CreateMutexW(std::ptr::null(), 0, lock_name.as_ptr());
    let duplicate = GetLastError() == ERROR_ALREADY_EXISTS;
    if lock.is_null() {
        return TRUE;
    }
    if duplicate {
        CloseHandle(lock);
        return TRUE;
    }
    let mut pinned = null_mut();
    // The game keeps the station and label callback until process exit.
    if GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        module.cast(),
        &mut pinned,
    ) == 0
    {
        CloseHandle(lock);
        return TRUE;
    }
    let _ = DATA.set(data);
    let _ = API.set(api);
    // Associate the persistent fiber with ViceHook so plugin reloads keep it running.
    register(host, radio_script);
    TRUE
}

fn guard_callback<T>(label: &str, body: impl FnOnce() -> T) -> Option<T> {
    match catch_unwind(AssertUnwindSafe(body)) {
        Ok(value) => Some(value),
        Err(payload) => {
            std::mem::forget(payload);
            log(&format!("{label}: internal error"));
            None
        }
    }
}

fn log(message: &str) {
    let Some(root) = DATA.get() else { return };
    if let Ok(mut file) = std::fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open(root.join("radio.log"))
    {
        let _ = writeln!(file, "{message}");
    }
}

extern "C" fn radio_script() {
    let _ = guard_callback("script", run_radio);
}

fn install_name_hook(game: usize) -> Result<(), String> {
    for (offset, expected) in [
        (TEXT_CORE, &[0x41, 0x57, 0x41, 0x56, 0x41, 0x55][..]),
        (
            STATION_ALLOC,
            &[0xBA, 0x10, 0, 0, 0, 0xE9, 0x36, 0x50, 0xE0, 0xFF],
        ),
        (
            STATION_CTOR,
            &[0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x38],
        ),
        (
            STATION_POST_INIT,
            &[0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53],
        ),
    ] {
        let mut bytes = vec![0; expected.len()];
        if !mem::bytes(game + offset, &mut bytes) || bytes != expected {
            return Err(format!("game code changed at {offset:#x}"));
        }
    }
    let patch = hook::redirect_call(
        game + NAME_CALL_SITE,
        game + TEXT_CORE,
        name_call,
        true,
        "radio wheel name",
    )?;
    BASE.store(game, Relaxed);
    hook::write_live(&[patch])
}

fn native(api: &ViceHook, id: u64, args: &[u64]) -> [u64; 2] {
    unsafe {
        (api.native_init)(id);
        for &arg in args {
            (api.native_push)(arg);
        }
        let result = (api.native_call)();
        if result.is_null() {
            [0; 2]
        } else {
            [*result, *result.add(1)]
        }
    }
}

fn tuned_in(api: &ViceHook) -> bool {
    let [ped, extra] = native(api, PLAYER_PED_ID, &[]);
    if (ped == 0 && extra == 0)
        || native(api, IS_PED_IN_ANY_VEHICLE, &[ped, extra, 0, 0, 0])[0] as u8 == 0
    {
        return false;
    }
    let [car, extra] = native(api, GET_VEHICLE_PED_IS_IN, &[ped, extra, 0]);
    (car != 0 || extra != 0)
        && native(api, GET_ENTITY_RADIO_IS_ON, &[car, extra, 0])[0] as u8 != 0
        && native(api, GET_PLAYER_RADIO_STATION_HASH, &[])[0] as u32 == STATION_HASH
}

fn run_radio() {
    let api = API.get().unwrap();
    let root = DATA.get().unwrap();
    let music = root.join("music");
    if let Err(error) = std::fs::create_dir_all(&music) {
        log(&format!("Cannot create music folder: {error}"));
        return;
    }
    let _ = std::fs::write(
        root.join("radio.log"),
        concat!("Radio Iran FM ", env!("CARGO_PKG_VERSION"), "\n"),
    );
    let game = unsafe { (api.game_base)() };
    if game == 0 || !unsafe { is_game_header(game) } {
        log("Radio disabled: expected the Xbox Series game build 1.0.2.1");
        return;
    }
    for id in [
        PLAYER_PED_ID,
        IS_PED_IN_ANY_VEHICLE,
        GET_VEHICLE_PED_IS_IN,
        GET_ENTITY_RADIO_IS_ON,
        GET_PLAYER_RADIO_STATION_HASH,
    ] {
        if unsafe { (api.native_exists)(id) } == 0 {
            log(&format!("Radio disabled: missing native {id:#x}"));
            return;
        }
    }
    if let Err(error) = install_name_hook(game) {
        log(&format!("Radio disabled: {error}"));
        return;
    }
    let player = media::Player::start(music);
    let mut radio_entity = 0;
    let mut playing = false;
    let mut shown = None;
    log("Waiting for the in-game radio");
    loop {
        let entity = mem::u64(game + RADIO_ENTITY).unwrap_or(0) as usize;
        let ready = entity != 0
            && mem::u32(entity + 0x964).is_some_and(|visible| visible != 0)
            && mem::u32(entity + 0x840).is_some_and(|count| (1..256).contains(&count));
        if !ready {
            radio_entity = 0;
        } else if entity != radio_entity {
            add_info_entry(entity);
            create_clone(game);
            if find_station(entity, STATION_HASH).is_some() {
                radio_entity = entity;
            }
        }
        let now_playing = ready && radio_entity == entity && tuned_in(api);
        if now_playing != playing {
            playing = now_playing;
            player.set_tuned(playing);
            log(if playing {
                "Tuned to Radio Iran FM"
            } else {
                "Left Radio Iran FM"
            });
        }
        let title = playing.then(|| player.current_title()).flatten();
        if title != shown {
            if let Some(title) = title.as_deref() {
                log(&format!("Now playing: {title}"));
                if let (Some(notify), Ok(text)) = (api.notify, CString::new(title)) {
                    unsafe { notify(text.as_ptr()) };
                }
            }
            shown = title;
        }
        unsafe { (api.script_wait)(100) };
    }
}

const RADIO_ENTITY: usize = 0x0AB5_CDF8;
const STATION_HASH: u32 = 0xCA93_9DA4;
const STATION_PLACE: u32 = 24000;
/// The station whose name hash is `hash` in entity `e`: its index, object and settings.
fn find_station(e: usize, hash: u32) -> Option<(usize, usize, usize)> {
    let n = mem::u32(e + 0x840)?.min(256) as usize;
    (0..n).find_map(|i| {
        let st = mem::u64(e + 0x40 + i * 8)? as usize;
        let s = mem::u64(st + 0x360)? as usize;
        (s != 0 && mem::u32(s + 0x08)? == hash).then_some((i, st, s))
    })
}

const STATION_ALLOC: usize = 0x04F9_7130; // (size) -> rage block, 16-aligned (jmp 0x04D9C170)
const STATION_CTOR: usize = 0x0198_4410; // (st, settings): [st+0x360] = settings, +0x3A8..+0x3E3 zeroed, [+0x61C] = -1
const STATION_POST_INIT: usize = 0x0242_ECB0; // (st): genre [st+0x380] from settings +0x14, walks settings +0x3C lists
const STATION_SIZE: usize = 0x660;
/// Settings copy: 0x40 bytes of header (06-verifs V3: lists at +0x40 + 0xC*i, count at +0x3C); the rest of
/// the block stays zero so any reader past the header sees no entry.
const CLONE_SETTINGS_SIZE: usize = 0x200;

fn create_clone(base: usize) {
    let Some(e) = mem::u64(base + RADIO_ENTITY)
        .map(|e| e as usize)
        .filter(|&e| e != 0)
    else {
        log("clone: no radio entity, nothing made");
        return;
    };
    let Some(n) = mem::u32(e + 0x840).map(|n| n as usize) else {
        return;
    };
    if n >= 256 {
        log(&format!(
            "clone: {n} stations already (max 256), nothing made"
        ));
        return;
    }
    if let Some((i, st, _)) = find_station(e, STATION_HASH) {
        log(&format!(
            "clone: 0x{STATION_HASH:08X} already there (index {i}, st 0x{st:X}), nothing made"
        ));
        return;
    }
    let Some((_, _, src)) = find_station(e, WKTT_HASH) else {
        log("clone: WKTT 0x8AA15692 not found, nothing made");
        return;
    };
    let mut c = vec![0u8; CLONE_SETTINGS_SIZE];
    if !mem::bytes(src, &mut c[..0x40]) {
        log("clone: WKTT settings unreadable, nothing made");
        return;
    }
    let flags = u32::from_le_bytes(c[1..5].try_into().unwrap());
    c[1..5].copy_from_slice(&(flags & !0x3C).to_le_bytes()); // neither locked (bits 2-3) nor hidden (4-5)
    c[8..12].copy_from_slice(&STATION_HASH.to_le_bytes());
    c[0x0C..0x10].copy_from_slice(&STATION_PLACE.to_le_bytes());
    // Clear the track-list count at +0x3C and its adjacent field at +0x38.
    c[0x38..0x40].fill(0);
    // shortcut: leaked on purpose; the station keeps a pointer to it ([st+0x360]) for the whole process.
    let c = Box::leak(c.into_boxed_slice()).as_mut_ptr() as usize;
    // SAFETY: the game's own allocator, constructor and post-init, on the script thread (as the natives
    // that change stations), with a block of the size the game frees (0x660).
    unsafe {
        let alloc: extern "C" fn(usize) -> usize = std::mem::transmute(base + STATION_ALLOC);
        let ctor: extern "C" fn(usize, usize) -> usize = std::mem::transmute(base + STATION_CTOR);
        let post: extern "C" fn(usize) = std::mem::transmute(base + STATION_POST_INIT);
        let st = alloc(STATION_SIZE);
        if st == 0 {
            log("clone: the game's allocator gave nothing, nothing made");
            return;
        }
        ctor(st, c);
        // The slot first, then the count (an index is only read below the count).
        let ok = mem::write(e + 0x40 + n * 8, &(st as u64).to_le_bytes())
            && mem::write(e + 0x840, &(n as u32 + 1).to_le_bytes());
        if !ok {
            log("clone: writing the station array FAILED");
            return;
        }
        post(st);
        // Re-sort and recount at the next radio update (0x0245DA9E), gate opened as for the reveal.
        let ok = mem::write(e + 0x978, &[1]) && mem::write(e + 0x97A, &[1]);
        log(if ok {
            "station: added to radio wheel"
        } else {
            "station: failed to mark radio wheel dirty"
        });
    }
}

const TEXT_CORE: usize = 0x0375_80D0;
const NAME_KEY: u32 = 0x8ADC_6879;
const NAME_CALL_SITE: usize = 0x00C3_F5FB;
const NAME_TEXT: &[u8] = b"Radio Iran FM\0";
/// Our text object (0 until made): a copy of the game's "WKTT" object with its string at +0x08 ours.
static NAME_OBJECT: AtomicUsize = AtomicUsize::new(0);
/// Bytes of the template object copied (the vtable at +0, the string at +0x08; the rest unknown).
const TEXT_OBJECT_SIZE: usize = 0x40;
static NAME_CHECKED: AtomicBool = AtomicBool::new(false);
static NAME_COLLISION: AtomicBool = AtomicBool::new(false);
static NAME_NO_TRACKER_LOGGED: AtomicBool = AtomicBool::new(false);

unsafe extern "C" fn name_call(r: *mut hook::Regs) {
    if guard_callback("station name", || resolve_name(r)).is_none() {
        (*r).rax = 0;
    }
}

unsafe fn resolve_name(r: *mut hook::Regs) {
    let r = &mut *r;
    r.rax = 0;
    let key = r.rdx as u32;
    let base = BASE.load(Relaxed);
    let core: extern "C" fn(u64, u32, u32, u64) -> usize = std::mem::transmute(base + TEXT_CORE);
    if key != NAME_KEY {
        return;
    }
    // r9 is the widget's text tracker: the core resets it (0x009B31B0) and fills it on a hit only
    // (0x009B30D0); the widget checks it each frame (0x00C3F40B). So the collision check is made
    // once with no tracker, and the tracker is filled by a real hit (WKTT's) before our object goes back.
    if !NAME_CHECKED.swap(true, Relaxed) && core(r.rcx, NAME_KEY, r.r8 as u32, 0) != 0 {
        NAME_COLLISION.store(true, Relaxed);
        log("name: key 0x8ADC6879 already exists in the game's text: left to the game");
    }
    if NAME_COLLISION.load(Relaxed) {
        return;
    }
    let wktt = core(r.rcx, WKTT_HASH, r.r8 as u32, r.r9);
    let mut obj = NAME_OBJECT.load(Relaxed);
    if obj == 0 {
        // The template: WKTT's own text object.
        let mut bytes = [0u8; TEXT_OBJECT_SIZE];
        if wktt == 0 || !mem::bytes(wktt, &mut bytes) {
            log("name: no WKTT text object to copy, the name stays empty");
            return;
        }
        bytes[8..16].copy_from_slice(&(NAME_TEXT.as_ptr() as u64).to_le_bytes());
        // shortcut: leaked, 8-aligned and never freed; if the game refcounts or frees text objects this must change.
        obj = Box::leak(Box::new(std::mem::transmute::<
            [u8; TEXT_OBJECT_SIZE],
            [u64; TEXT_OBJECT_SIZE / 8],
        >(bytes)))
        .as_ptr() as usize;
        NAME_OBJECT.store(obj, Relaxed);
    }
    if wktt == 0 && !NAME_NO_TRACKER_LOGGED.swap(true, Relaxed) {
        log("name: WKTT lookup missed on this call, the tracker stays empty");
    }
    r.rax = obj as u64;
}

const WKTT_HASH: u32 = 0x8AA1_5692;
fn add_info_entry(e: usize) {
    let (Some(table), Some(n), Some(cap)) =
        (mem::u64(e + 0x08), mem::u32(e + 0x10), mem::u32(e + 0x12))
    else {
        log("station info: info table unreadable, nothing written");
        return;
    };
    let (table, n, cap) = (
        table as usize,
        (n & 0xFFFF) as usize,
        (cap & 0xFFFF) as usize,
    );
    if n > 256 {
        log("station info: unexpected entry count");
        return;
    }
    let mut old = vec![0u8; n * 0x18];
    if table == 0 || n == 0 || !mem::bytes(table, &mut old) {
        log("station info: info table empty or unreadable, nothing written");
        return;
    }
    let hash_at = |j: usize| u32::from_le_bytes(old[j * 0x18..j * 0x18 + 4].try_into().unwrap());
    if (0..n).any(|j| hash_at(j) == STATION_HASH) {
        log(&format!(
            "station info: 0x{STATION_HASH:08X} already in the info table, nothing written"
        ));
        return;
    }
    let Some(w) = (0..n).find(|&j| hash_at(j) == WKTT_HASH) else {
        log("station info: WKTT 0x8AA15692 not in the info table, nothing written");
        return;
    };
    let mut entry = old[w * 0x18..(w + 1) * 0x18].to_vec();
    entry[..4].copy_from_slice(&STATION_HASH.to_le_bytes());
    // f4: the wheel's text key for the name; ours, answered by `name_call`.
    entry[4..8].copy_from_slice(&NAME_KEY.to_le_bytes());
    let count = ((n + 1) as u16).to_le_bytes();
    let ok = if cap > n && cap <= 0x1000 {
        mem::write(table + n * 0x18, &entry) && mem::write(e + 0x10, &count)
    } else {
        // u64 cells: 8-aligned, like the game's own buffer.
        let buf: &'static mut [u64] = vec![0u64; (n + 1) * 3].leak();
        let new = buf.as_mut_ptr() as usize;
        let ok = mem::write(new, &old)
            && mem::write(new + n * 0x18, &entry)
            && mem::write(e + 0x08, &(new as u64).to_le_bytes())
            && mem::write(e + 0x10, &count);
        // The capacity follows only if the field looked like one.
        ok && (cap < n || cap > 0x1000 || mem::write(e + 0x12, &count))
    };
    log(&if ok {
        format!("station info: entry for 0x{STATION_HASH:08X} added (copy of WKTT: hash and name key changed)")
    } else {
        "station info: a write FAILED".into()
    });
}

unsafe fn is_game_header(base: usize) -> bool {
    let mut h = [0u8; 0x400];
    let mut read = 0usize;
    if ReadProcessMemory(
        GetCurrentProcess(),
        base as *const c_void,
        h.as_mut_ptr().cast(),
        h.len(),
        &mut read,
    ) == 0
        || read != h.len()
        || &h[..2] != b"MZ"
    {
        return false;
    }
    let pe = u32::from_le_bytes([h[0x3c], h[0x3d], h[0x3e], h[0x3f]]) as usize;
    if pe + 24 + 60 > h.len() || &h[pe..pe + 4] != b"PE\0\0" {
        return false;
    }
    let u16_at = |o: usize| u16::from_le_bytes([h[o], h[o + 1]]);
    let u32_at = |o: usize| u32::from_le_bytes([h[o], h[o + 1], h[o + 2], h[o + 3]]);
    u16_at(pe + 4) == GAME_MACHINE
        && u32_at(pe + 8) == GAME_TIMESTAMP
        && u32_at(pe + 24 + 56) == GAME_SIZE_OF_IMAGE
}
