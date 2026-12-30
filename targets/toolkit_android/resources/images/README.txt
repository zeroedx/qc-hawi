Put any of uefisecapp.img, android_esp.img and qmcs.img in this folder, then execute build.sh in a script-capable file manager.
If android_esp.img is absent, abl.img or LinuxLoader.efi is also accepted.
Present images are processed; missing images are skipped. Results: uefisecapp.img and qmcs.img at the toolkit root, the stock LinuxLoader as efisp/boot.efi. qmcs.img receives EFI/Boot/BootMenu.efi, EFI/Boot/bds.efi and efisp/MemPatchDrv.efi.

将 uefisecapp.img、android_esp.img、qmcs.img 中任意几个放入此文件夹，然后用支持脚本的文件管理器执行 build.sh。
没有 android_esp.img 时，也接受 abl.img 或 LinuxLoader.efi。
有对应文件就处理，没有就跳过。输出 uefisecapp.img 和 qmcs.img 放工具包根目录，原厂 LinuxLoader 作为 efisp/boot.efi。qmcs.img 会写入 EFI/Boot/BootMenu.efi、EFI/Boot/bds.efi 与 efisp/MemPatchDrv.efi。
