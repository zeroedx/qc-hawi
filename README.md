# qc-hawi

[中文](README_zh.md) · [Build artifacts](https://github.com/zeroedx/qc-hawi/actions/workflows/build.yml) · [Changelog](CHANGELOG.md) · [Notices](NOTICE.md)

Bootloader patches, a boot menu, and image tools for the Hawi platform (Snapdragon 8 Elite Gen 6 / Snapdragon 8 Elite Extreme Gen 6, `SM8950` / `SM8975`).

This repository is a fork/adaptation of [cvhhji/gbl_root_hawi](https://github.com/cvhhji/gbl_root_hawi) (by zaomi). The boot chain follows the **MemPatchDrv in-memory patching** approach from [XingChenRS/qc-hawi-customloader](https://github.com/XingChenRS/qc-hawi-customloader): the stock LinuxLoader in `android_esp` is kept, and only `AvbSlotVerify` is patched in memory. The on-disk loader is never replaced, which keeps the QTVM/TrustedVM verification chain (face unlock) intact.

```text
Stock UEFI + patched current-slot UefiSecApp (SecureBoot=0, BootNext=Boot7777)
  -> qmcs:/EFI/Boot/BootMenu.efi (silent 1 s)
       -> qmcs:/efisp/MemPatchDrv.efi (resident)
       -> returns EFI_WARN_STALE_DATA
  -> stock LinuxLoader in android_esp (AvbSlotVerify patched in memory by MemPatchDrv)
  -> Android
```

Holding volume-down at boot makes BootMenu enter the `bds.efi` menu and Superfastboot after installing the resident driver. Hawi does not downgrade ABL.

## Differences from upstream

- **Boot chain**: the old BDS + custom `boot.efi` replacement is gone. The stock LinuxLoader in `android_esp` stays untouched; `persist/efisp/boot.efi` is only a copy of the stock loader extracted from the target slot's `android_esp` for the volume-down `bds.efi` menu.
- **Toolkits**: `toolkit_android` and `toolkit_windows` no longer ship `patch_abl` and no longer patch LinuxLoader. `qmcs.img` receives `EFI/Boot/BootMenu.efi`, `EFI/Boot/bds.efi` and `efisp/MemPatchDrv.efi`.
- **CI**: builds only `magisk_module`, `toolkit_android` and `toolkit_windows`, verifies the unpacked output, then uploads artifacts.
- **Module scripts**: `customize.sh`, `bl_flasher.sh` and `first_stage.sh` follow upstream `gbl_root_hawi@e632a3d`; only the module ID is changed to `qchawi`.
- `targets/toolkit_linux` is still on the legacy chain (`patch_abl`, writes only `bds.efi`), is not built by CI, and is not recommended.

## Compatibility

Platform detection accepts `SM8950` and `SM8975`, without a model whitelist. Root, compatible UefiSecApp and loader images, and mounted `qmcs` and `persist` filesystems are required. An unlocked bootloader is recommended. Baseband Guard in the kernel can block writes.

A matching SoC alone does not establish firmware compatibility. Image features, partitions, and qmcs geometry are checked before writes. OnePlus-specific warning patches are optional on other brands, including Xiaomi. The vendor_boot patch remains OnePlus-only.

## Downloads

This repository does not publish Releases; artifacts are built by GitHub Actions. Open the latest successful run of [Build CI](https://github.com/zeroedx/qc-hawi/actions/workflows/build.yml) and download from the **Artifacts** section:

| Asset | Use |
| --- | --- |
| `magisk_module.zip` | Module and WebUI for KernelSU, Magisk, or APatch |
| `toolkit_android.zip` | Standalone Android arm64 tools |
| `toolkit_windows.zip` | Windows image tools |

## Module installation

The module asks for a language, optional first-stage and vendor_boot patches, then an installation mode.

- **First deployment**: patches the **current slot's own UefiSecApp** (pointing at `qmcs:\EFI\Boot\BootMenu.efi`), writes `BootMenu.efi`, `bds.efi` and `MemPatchDrv.efi` into qmcs, and extracts the stock LinuxLoader from that slot's `android_esp` as `persist/efisp/boot.efi`.
- **Module-only update**: keeps existing boot files.
- The module does not retain partition-image backups. Uninstalling it removes the management files only; deployed boot files stay in place.

## OTA and partition patches

The first-stage patch changes initial mount verification in `init_boot`, allowing modified checked partitions to be mounted. It supports stock `init` and root's saved `init.real`, preserving the rest of the ramdisk. The vendor_boot patch changes how `oplus_secure_guard_new` is loaded and is **for OnePlus devices only**. Both patches are optional.

After an OTA and before rebooting, process the other slot: write the current slot's patched UefiSecApp into the target slot (the target keeps using the current slot's patch) and copy the stock LinuxLoader from the target slot's `android_esp` into `persist/efisp/boot.efi`. Slot A targets B; B targets A. Update qmcs is enabled by default; select first-stage and vendor_boot if needed for the new firmware. Writes are verified by readback.

## Image tools

Put images from the same device and firmware in the toolkit's `images/` directory:

```text
images/
  uefisecapp.img
  android_esp.img
  qmcs.img
```

Double-click `build.bat` on Windows; on Android, run `sh build.sh` from a terminal or a file manager that supports scripts. Each available input is processed; missing inputs are skipped. Loader inputs are tried in this order: `android_esp.img`, `abl.img`, `LinuxLoader.efi`.

Output:

```text
uefisecapp.img          # patched UefiSecApp
qmcs.img                # BootMenu.efi / bds.efi / MemPatchDrv.efi written in
efisp/boot.efi          # stock LinuxLoader
efisp/settings.fat
qmcs/
  EFI/Boot/BootMenu.efi
  EFI/Boot/bds.efi
  efisp/MemPatchDrv.efi
```

`qmcs.img` keeps existing non-boot files; the LinuxLoader is no longer patched. Repeated runs preserve existing menu settings. Toolkits only generate files; use the module to update mounted phone filesystems.

## Boot menu and files

The menu clears the input queue after partition discovery and checks Volume Up for two seconds. Use volume keys to select and the power key to confirm. Android Tools includes Reboot Tools, BL Tools, and ARB Tools; Return at the bottom of Superfastboot goes back to the menu.

| File | Location |
| --- | --- |
| Launcher | `/mnt/vendor/qmcs/EFI/Boot/BootMenu.efi` |
| Resident driver | `/mnt/vendor/qmcs/efisp/MemPatchDrv.efi` |
| BDS menu (volume-down) | `/mnt/vendor/qmcs/EFI/Boot/bds.efi` |
| Stock Android loader | `/mnt/vendor/persist/efisp/boot.efi` |
| Previous-loader entry | `persist/efisp/boot_backup.efi`, retained when replacing different content |
| Entries and tools | `persist/efisp/BOOTENTRIES`, `persist/efisp/tools/` |
| Menu settings | `persist/efisp/settings.fat` |
| Module log | `tmp/flash.log` inside the module |

## Building

Use Linux with GCC, Clang, LLD, LLVM, Make, ZIP, Python 3, `uuid-dev`, `liblzma-dev`, and `libssl-dev`. Windows targets require MinGW-w64; Android targets require the NDK; the Rust target requires `aarch64-unknown-uefi`.

```sh
export NDK_PATH=/path/to/android-ndk
python3 -m pip install tree-sitter-language-pack==1.29.0
rustup target add aarch64-unknown-uefi
make -C submodules/uefi build tools
make target_magisk_module
make target_toolkit_android
make target_toolkit_windows
```

This is the same flow used by CI; see [`.github/workflows/build.yml`](.github/workflows/build.yml).

## Sources and license

- Baseline: [cvhhji/gbl_root_hawi](https://github.com/cvhhji/gbl_root_hawi) (`e632a3d`, by zaomi), originally derived from [cvhhji/gbl_root_canoe](https://github.com/cvhhji/gbl_root_canoe).
- Boot chain reference: [XingChenRS/qc-hawi-customloader](https://github.com/XingChenRS/qc-hawi-customloader).
- See [NOTICE.md](NOTICE.md), [Contributors.md](Contributors.md) and [LICENSE](LICENSE).
