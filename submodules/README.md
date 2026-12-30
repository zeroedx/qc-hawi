# Build dependencies

| Directory | Purpose |
| --- | --- |
| `uefi` | BDS menu and the three standalone EFI tools. |
| `bootmenu` | Rust BootMenu.efi launcher: loads MemPatchDrv and hands off to the stock LinuxLoader (volume-down enters `bds.efi`). |
| `mempatch` | Rust MemPatchDrv.efi resident driver: patches the stock LinuxLoader in memory. |
| `hawi_ta` | Native UefiSecApp patcher and its payload. |
| `hawi_image` | FAT image update, settings and geometry tools. |
| `ablfvextractor` | LinuxLoader extraction from firmware volumes. |
| `patcher` | Legacy AArch64 loader patching (no longer used by the BootMenu/MemPatchDrv chain). |
| `magisk_tools` | Module installer and optional Android partition tool. |
