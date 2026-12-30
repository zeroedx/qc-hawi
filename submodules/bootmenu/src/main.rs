#![no_main]
#![no_std]

//! Minimal BootMenu.efi for the qc-hawi style boot chain on Hawi.
//!
//! UefiSecApp (patched by hawi_ta) reads BootNext / Boot#### and starts this
//! application from qmcs instead of the stock LinuxLoader. Normal boot:
//!   1. silently wait 1000 ms while polling the volume-down key;
//!   2. load and start the resident MemPatchDrv from `\efisp\MemPatchDrv.efi`;
//!   3. return EFI_WARN_STALE_DATA so UefiSecApp falls back to the stock
//!      LinuxLoader in android_esp, whose AvbSlotVerify is patched in memory.
//!
//! Holding volume-down during the window instead chain-loads
//! `\EFI\Boot\bds.efi` (the gbl_root_hawi menu / Superfastboot) after the
//! driver is resident, then returns EFI_WARN_STALE_DATA.
//!
//! Keeping the stock LinuxLoader on disk keeps the QTVM/Gunyah verification
//! chain (trustedvm, face TA) intact.

extern crate alloc;

use alloc::vec::Vec;
use core::ffi::c_void;
use core::time::Duration;

use uefi::boot::{self, OpenProtocolAttributes, OpenProtocolParams};
use uefi::fs::FileSystem;
use uefi::prelude::*;
use uefi::proto::console::text::{Input, InputEx, Key, ScanCode};
use uefi::proto::loaded_image::LoadedImage;
use uefi::{CStr16, Guid, Status, cstr16, guid};
use uefi_raw::Boolean;
use uefi_raw::protocol::device_path::DevicePathProtocol as RawDevicePath;
use uefi_raw::table::boot::BootServices as RawBootServices;

type LoadImageFn = unsafe extern "efiapi" fn(
    boot_policy: Boolean,
    parent_image_handle: *mut c_void,
    device_path: *const RawDevicePath,
    source_buffer: *const u8,
    source_size: usize,
    image_handle: *mut *mut c_void,
) -> Status;

type StartImageFn = unsafe extern "efiapi" fn(
    image_handle: *mut c_void,
    exit_data_size: *mut usize,
    exit_data: *mut *mut u16,
) -> Status;

const SESSION_GUARD: Guid = guid!("7d2b5a41-6c0e-4f3a-9d1b-2e8f4c6a9b03");
const DEVICE_PATH_GUID: Guid = guid!("09576e91-6d3f-11d2-8e39-00a0c969723b");
const NATIVE_FALLBACK: Status = Status::WARN_STALE_DATA;

const VOL_DOWN_WINDOW_MS: u32 = 1000;
const KEY_POLL_INTERVAL_MS: u32 = 20;
/// Qualcomm firmware reports the volume-down key with this OEM scan code.
const QCOM_SCAN_VOL_DOWN: u16 = 0x0105;

const DRIVER_PATHS: [&CStr16; 2] = [
    cstr16!(r"\efisp\MemPatchDrv.efi"),
    cstr16!(r"\EFI\Boot\MemPatchDrv.efi"),
];
const MENU_PATH: &CStr16 = cstr16!(r"\EFI\Boot\bds.efi");

fn raw_boot_services() -> Option<*mut RawBootServices> {
    let system_table = uefi::table::system_table_raw()?;
    let services = unsafe { system_table.as_ref().boot_services };
    (!services.is_null()).then_some(services)
}

fn guard_present(bt: *mut RawBootServices) -> bool {
    let mut interface: *mut c_void = core::ptr::null_mut();
    let status = unsafe {
        ((*bt).locate_protocol)(&SESSION_GUARD, core::ptr::null_mut(), &mut interface)
    };
    status == Status::SUCCESS
}

fn install_guard() {
    unsafe {
        let _ = boot::install_protocol_interface(None, &SESSION_GUARD, core::ptr::null_mut());
    }
}

fn read_file(path: &CStr16) -> Option<Vec<u8>> {
    let handle = boot::image_handle();
    let fs = boot::get_image_file_system(handle).ok()?;
    let mut fs = FileSystem::new(fs);
    let path: &uefi::fs::Path = path.into();
    fs.read(path).ok()
}

fn is_vol_down(key: &Key) -> bool {
    match key {
        Key::Special(code) => {
            *code == ScanCode::DOWN
                || *code == ScanCode::PAGE_DOWN
                || *code == ScanCode(QCOM_SCAN_VOL_DOWN)
        }
        Key::Printable(_) => false,
    }
}

fn open_input_ex() -> Option<uefi::boot::ScopedProtocol<InputEx>> {
    let handle = boot::get_handle_for_protocol::<InputEx>().ok()?;
    unsafe {
        boot::open_protocol::<InputEx>(
            OpenProtocolParams {
                handle,
                agent: boot::image_handle(),
                controller: None,
            },
            OpenProtocolAttributes::GetProtocol,
        )
    }
    .ok()
}

fn open_input() -> Option<uefi::boot::ScopedProtocol<Input>> {
    let handle = boot::get_handle_for_protocol::<Input>().ok()?;
    unsafe {
        boot::open_protocol::<Input>(
            OpenProtocolParams {
                handle,
                agent: boot::image_handle(),
                controller: None,
            },
            OpenProtocolAttributes::GetProtocol,
        )
    }
    .ok()
}

/// Silently wait for the volume-down key within the boot window. The input
/// queues are reset first so earlier keystrokes are not carried into the
/// detection window, matching the vendor BootMenu behaviour.
fn detect_vol_down() -> bool {
    let mut input_ex = open_input_ex();
    let mut input = open_input();
    if let Some(ex) = input_ex.as_mut() {
        let _ = ex.reset(false);
    }
    if let Some(plain) = input.as_mut() {
        let _ = plain.reset(false);
    }

    let mut elapsed = 0u32;
    while elapsed < VOL_DOWN_WINDOW_MS {
        if let Some(ex) = input_ex.as_mut() {
            if let Ok(Some(data)) = ex.read_key() {
                if is_vol_down(&data.key) {
                    return true;
                }
            }
        }
        if let Some(plain) = input.as_mut() {
            if let Ok(Some(key)) = plain.read_key() {
                if is_vol_down(&key) {
                    return true;
                }
            }
        }
        boot::stall(Duration::from_millis(KEY_POLL_INTERVAL_MS as u64));
        elapsed += KEY_POLL_INTERVAL_MS;
    }
    false
}

/// Bytes of the device path of `device`, END_ENTIRE node excluded.
fn device_path_prefix(bt: *mut RawBootServices, device: *mut c_void) -> Option<Vec<u8>> {
    let mut raw: *mut c_void = core::ptr::null_mut();
    let status = unsafe { ((*bt).handle_protocol)(device, &DEVICE_PATH_GUID, &mut raw) };
    if status != Status::SUCCESS || raw.is_null() {
        return None;
    }

    let mut prefix = Vec::new();
    let mut cursor = raw as *const u8;
    for _ in 0..64 {
        let (major, minor) = unsafe { (*cursor, *cursor.add(1)) };
        let length = u16::from_le_bytes(unsafe { [*cursor.add(2), *cursor.add(3)] }) as usize;
        if length < 4 {
            return None;
        }
        if major == 0x7f && minor == 0xff {
            return Some(prefix);
        }
        prefix.extend_from_slice(unsafe { core::slice::from_raw_parts(cursor, length) });
        cursor = unsafe { cursor.add(length) };
    }
    None
}

fn file_path_node(path: &CStr16) -> Option<Vec<u8>> {
    let units = path.to_u16_slice_with_nul();
    let length = 4usize.checked_add(units.len().checked_mul(2)?)?;
    let length = u16::try_from(length).ok()?;
    let mut node = Vec::with_capacity(length as usize);
    node.push(0x04);
    node.push(0x04);
    node.extend_from_slice(&length.to_le_bytes());
    for unit in units {
        node.extend_from_slice(&unit.to_le_bytes());
    }
    Some(node)
}

fn full_device_path(prefix: &[u8], path: &CStr16) -> Option<Vec<u8>> {
    let mut device_path = Vec::with_capacity(prefix.len() + 128);
    device_path.extend_from_slice(prefix);
    device_path.extend_from_slice(&file_path_node(path)?);
    device_path.extend_from_slice(&[0x7f, 0xff, 0x04, 0x00]);
    Some(device_path)
}

fn load_image(
    bt: *mut RawBootServices,
    parent: *mut c_void,
    device_path: &[u8],
    source: Option<&[u8]>,
) -> Option<*mut c_void> {
    let (buffer, size) = match source {
        Some(bytes) => (bytes.as_ptr(), bytes.len()),
        None => (core::ptr::null(), 0),
    };
    let mut image: *mut c_void = core::ptr::null_mut();
    let load: LoadImageFn = unsafe { (*bt).load_image };
    let status = unsafe {
        load(
            Boolean::FALSE,
            parent,
            device_path.as_ptr().cast::<RawDevicePath>(),
            buffer,
            size,
            &mut image,
        )
    };
    (status == Status::SUCCESS && !image.is_null()).then_some(image)
}

fn start_image(bt: *mut RawBootServices, image: *mut c_void) -> Status {
    let start: StartImageFn = unsafe { (*bt).start_image };
    unsafe { start(image, core::ptr::null_mut(), core::ptr::null_mut()) }
}

fn load_and_start(
    bt: *mut RawBootServices,
    image_handle: Handle,
    device_path: &[u8],
    bytes: &[u8],
) -> bool {
    let parent = image_handle.as_ptr();
    let image = load_image(bt, parent, device_path, None)
        .or_else(|| load_image(bt, parent, device_path, Some(bytes)));
    match image {
        Some(handle) => {
            let _ = start_image(bt, handle);
            true
        }
        None => false,
    }
}

struct OwnImage {
    base: usize,
    size: usize,
    device: *mut c_void,
}

fn own_image(image_handle: Handle) -> Option<OwnImage> {
    let loaded = unsafe {
        boot::open_protocol::<LoadedImage>(
            OpenProtocolParams {
                handle: image_handle,
                agent: image_handle,
                controller: None,
            },
            OpenProtocolAttributes::GetProtocol,
        )
    }
    .ok()?;
    let (base, size) = loaded.info();
    Some(OwnImage {
        base: base as usize,
        size: size as usize,
        device: loaded.device()?.as_ptr(),
    })
}

fn is_own_image(bytes: &[u8], own: &OwnImage) -> bool {
    if own.base == 0 || own.size == 0 || bytes.len() != own.size {
        return false;
    }
    let image = unsafe { core::slice::from_raw_parts(own.base as *const u8, own.size) };
    image == bytes
}

#[entry]
fn main() -> Status {
    let _ = uefi::helpers::init();
    let image_handle = boot::image_handle();

    let Some(bt) = raw_boot_services() else {
        return Status::UNSUPPORTED;
    };
    if guard_present(bt) {
        return NATIVE_FALLBACK;
    }
    unsafe {
        let _ = ((*bt).set_watchdog_timer)(0, 0x10000, 0, core::ptr::null_mut());
    }
    install_guard();

    let menu_requested = detect_vol_down();

    let Some(own) = own_image(image_handle) else {
        return NATIVE_FALLBACK;
    };
    let Some(prefix) = device_path_prefix(bt, own.device) else {
        return NATIVE_FALLBACK;
    };

    // The resident driver patches every LinuxLoader-like image loaded later,
    // including the stock loader UefiSecApp starts after this application
    // returns and the gbl_root_hawi menu when volume-down was held.
    for path in DRIVER_PATHS {
        let Some(bytes) = read_file(path) else { continue };
        let Some(device_path) = full_device_path(&prefix, path) else { continue };
        if load_and_start(bt, image_handle, &device_path, &bytes) {
            break;
        }
    }

    if menu_requested {
        if let Some(bytes) = read_file(MENU_PATH) {
            if !is_own_image(&bytes, &own) {
                if let Some(device_path) = full_device_path(&prefix, MENU_PATH) {
                    let _ = load_and_start(bt, image_handle, &device_path, &bytes);
                }
            }
        }
    }

    NATIVE_FALLBACK
}
