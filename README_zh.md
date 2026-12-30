# qc-hawi

[English](README.md) · [构建产物](https://github.com/zeroedx/qc-hawi/actions/workflows/build.yml) · [更新日志](CHANGELOG.md) · [来源与许可](NOTICE.md)

Hawi 平台（骁龙 8 Elite Gen 6 / 骁龙 8 Elite Extreme Gen 6，`SM8950` / `SM8975`）的伪回锁模块、启动菜单和镜像修补工具。

本项目基于 [cvhhji/gbl_root_hawi](https://github.com/cvhhji/gbl_root_hawi)（作者 zaomi）改造，启动链采用 [XingChenRS/qc-hawi-customloader](https://github.com/XingChenRS/qc-hawi-customloader) 的 **MemPatchDrv 内存补丁方案**：保留原厂 `android_esp` 中的 LinuxLoader，只在内存中修补 `AvbSlotVerify`，不再替换原厂加载器，从而保持 QTVM/TrustedVM 认证链完整（人脸解锁可用）。

```text
原厂 UEFI + 修补后的本槽 UefiSecApp（SecureBoot=0，BootNext=Boot7777）
  -> qmcs:/EFI/Boot/BootMenu.efi（静默 1 秒）
       -> qmcs:/efisp/MemPatchDrv.efi（驻留内存）
       -> 返回 EFI_WARN_STALE_DATA
  -> android_esp 原厂 LinuxLoader（内存中被 MemPatchDrv 修补 AvbSlotVerify）
  -> Android
```

开机按住音量下时，BootMenu 在加载驻留驱动后进入 `bds.efi` 菜单与 Superfastboot。Hawi 不降级 ABL。

## 与原项目的区别

- **启动链**：不再使用旧的 BDS + 自定义 `boot.efi` 替换方案；`android_esp` 中的原厂 LinuxLoader 保持不变，`persist/efisp/boot.efi` 只是从目标槽 `android_esp` 提取的原厂加载器副本，供音量下 `bds.efi` 菜单使用。
- **工具包**：`toolkit_android` / `toolkit_windows` 已移除 `patch_abl`，不再修补 LinuxLoader；`qmcs.img` 会写入 `EFI/Boot/BootMenu.efi`、`EFI/Boot/bds.efi` 与 `efisp/MemPatchDrv.efi` 三个文件。
- **CI**：只构建 `magisk_module`、`toolkit_android`、`toolkit_windows`，并在解包校验后上传 Artifacts。
- **模块脚本**：`customize.sh`、`bl_flasher.sh`、`first_stage.sh` 沿用上游 `gbl_root_hawi@e632a3d` 逻辑，仅将模块 ID 改为 `qchawi`。
- `targets/toolkit_linux` 仍为旧链路（`patch_abl`，只写入 `bds.efi`），未纳入 CI，也不建议使用。

## 适用范围

按芯片平台识别 `SM8950`、`SM8975`，不限制设备型号。设备需要 root、兼容的 UefiSecApp 与加载器，以及已挂载的 `qmcs` 和 `persist`。请尽量解锁 BL 使用；内核中的 Baseband Guard 可能阻止写入。

同芯片不代表所有固件都兼容。工具会检查输入特征、分区和 qmcs 的文件系统几何；无法确认时停止处理。小米等其他品牌跳过一加专用加载器警告补丁，vendor_boot 修补仍仅限一加。

## 下载

本仓库不发布 Release，产物由 GitHub Actions 构建。打开 [Build CI](https://github.com/zeroedx/qc-hawi/actions/workflows/build.yml) 最新一次成功运行，在页面底部 **Artifacts** 下载：

| 文件 | 用途 |
| --- | --- |
| `magisk_module.zip` | KernelSU、Magisk、APatch 模块及 WebUI |
| `toolkit_android.zip` | Android arm64 独立工具包 |
| `toolkit_windows.zip` | Windows 一键镜像修补 |

## 模块安装

模块安装时依次选择语言、first-stage、vendor_boot，再选择是否首次部署。

- **首次部署**：处理**当前槽自身的 UefiSecApp**（指向 `qmcs:\EFI\Boot\BootMenu.efi`），将 `BootMenu.efi`、`bds.efi` 与 `MemPatchDrv.efi` 写入 qmcs，并从该槽 `android_esp` 提取原厂 LinuxLoader 作为 `persist/efisp/boot.efi`。
- **仅更新模块**：保留现有启动文件。
- 模块不保存分区镜像备份。卸载模块只移除管理程序，已部署的启动内容仍保留。

## OTA 与分区修补

first-stage 修补 `init_boot` 中 Android 首次挂载阶段的校验，使修改过、受校验的分区也能挂载。支持官方 `init` 和 root 保存的 `init.real`，保留其余 ramdisk。vendor_boot 修补用于处理 `oplus_secure_guard_new`，**仅限一加设备使用**。两项均可单独选择。

OTA 安装完成、重启前处理另一槽：把当前槽已修补的 UefiSecApp 写入目标槽（目标槽继续使用当前槽的修补结果），并从目标槽 `android_esp` 提取原厂 LinuxLoader 更新 `persist/efisp/boot.efi`。当前 A 对应目标 B，当前 B 对应目标 A。"更新 qmcs"默认开启；first-stage、vendor_boot 按本次需要勾选。写入后读回校验。

## 一键修补工具

把同一设备、同一固件的镜像放入工具包的 `images/`：

```text
images/
  uefisecapp.img
  android_esp.img
  qmcs.img
```

Windows 双击 `build.bat`；Android 用支持脚本的文件管理器或终端执行 `sh build.sh`。**有哪个镜像就处理哪个，没有就跳过**。加载器输入按 `android_esp.img`、`abl.img`、`LinuxLoader.efi` 的顺序查找。

输出：

```text
uefisecapp.img          # 已修补的 UefiSecApp
qmcs.img                # 已写入 BootMenu.efi / bds.efi / MemPatchDrv.efi
efisp/boot.efi          # 原厂 LinuxLoader
efisp/settings.fat
qmcs/
  EFI/Boot/BootMenu.efi
  EFI/Boot/bds.efi
  efisp/MemPatchDrv.efi
```

`qmcs.img` 会保留原有非启动文件；不再修补 LinuxLoader。重复执行保留已有菜单设置。工具包只生成文件，手机上自动更新已挂载目录请使用模块。

## 启动菜单与文件位置

分区枚举后清空输入队列，检测音量上键 2 秒。菜单用音量键选择、电源键确认。Android Tools 中提供 Reboot Tools、BL Tools、ARB Tools；Superfastboot 最下面的"返回"直接回到菜单。

| 内容 | 位置 |
| --- | --- |
| 启动器 | `/mnt/vendor/qmcs/EFI/Boot/BootMenu.efi` |
| 驻留驱动 | `/mnt/vendor/qmcs/efisp/MemPatchDrv.efi` |
| BDS 菜单（音量下） | `/mnt/vendor/qmcs/EFI/Boot/bds.efi` |
| 原厂 Android 加载器 | `/mnt/vendor/persist/efisp/boot.efi` |
| 旧加载器回退项 | `persist/efisp/boot_backup.efi`，替换内容时保留 |
| 启动项与工具 | `persist/efisp/BOOTENTRIES`、`persist/efisp/tools/` |
| 菜单设置 | `persist/efisp/settings.fat` |
| 模块日志 | 模块目录的 `tmp/flash.log` |

## 从源码构建

使用 Linux，安装 GCC、Clang、LLD、LLVM、Make、ZIP、Python 3、`uuid-dev`、`liblzma-dev` 和 `libssl-dev`。Windows 目标需要 MinGW-w64；Android 目标需要 NDK；Rust 目标需要 `aarch64-unknown-uefi`。

```sh
export NDK_PATH=/path/to/android-ndk
python3 -m pip install tree-sitter-language-pack==1.29.0
rustup target add aarch64-unknown-uefi
make -C submodules/uefi build tools
make target_magisk_module
make target_toolkit_android
make target_toolkit_windows
```

CI 执行的就是以上流程，完整步骤见 [`.github/workflows/build.yml`](.github/workflows/build.yml)。

## 来源与许可

- 基线：[cvhhji/gbl_root_hawi](https://github.com/cvhhji/gbl_root_hawi)（`e632a3d`，作者 zaomi），更早源自 [cvhhji/gbl_root_canoe](https://github.com/cvhhji/gbl_root_canoe)。
- 启动链参考：[XingChenRS/qc-hawi-customloader](https://github.com/XingChenRS/qc-hawi-customloader)。
- 详见 [NOTICE.md](NOTICE.md)、[Contributors.md](Contributors.md) 与 [LICENSE](LICENSE)。
