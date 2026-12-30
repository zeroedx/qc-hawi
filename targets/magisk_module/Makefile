BOOTMENU_DIR ?= ../../submodules/uefi/build
RUST_TARGET ?= aarch64-unknown-uefi

build:
	rm -rf build/module build/magisk_module.zip
	mkdir -p build/module
	cp -r module/. build/module/
	set -a; . ../../VERSION; set +a; \
	  sed -e "s/@VERSION@/$$VERSION/" -e "s/@VERSION_CODE@/$$VERSION_CODE/" \
	  module/module.prop.in > build/module/module.prop
	rm build/module/module.prop.in
	$(MAKE) -C ../../submodules/hawi_ta build_android
	$(MAKE) -C ../../submodules/hawi_image build_android
	$(MAKE) -C ../../submodules/ablfvextractor build_android
	$(MAKE) -C ../../submodules/magisk_tools build_android
	cd ../../submodules/bootmenu && cargo build --release --target $(RUST_TARGET) --bin bootmenu
	cd ../../submodules/mempatch && cargo build --release --target $(RUST_TARGET) --bin mempatch
	cp $(BOOTMENU_DIR)/BDS.efi build/module/bds.efi
	cp $(BOOTMENU_DIR)/ArbTools.efi $(BOOTMENU_DIR)/BLTools.efi $(BOOTMENU_DIR)/RebootTools.efi build/module/efisp/tools/
	cp ../../submodules/bootmenu/target/$(RUST_TARGET)/release/bootmenu.efi build/module/BootMenu.efi
	cp ../../submodules/mempatch/target/$(RUST_TARGET)/release/mempatch.efi build/module/MemPatchDrv.efi
	cp ../../submodules/hawi_ta/build/hawi_ta_android build/module/bin/hawi_ta
	cp ../../submodules/hawi_image/build/hawi_image_android build/module/bin/hawi_image
	cp ../../submodules/ablfvextractor/build/extractfv_android build/module/bin/extractfv
	cp ../../submodules/magisk_tools/build/patch_tools build/module/bin/patch_tools
	mkdir -p build/module/META-INF/com/google/android
	cp ../../submodules/magisk_tools/build/magisk-src/scripts/module_installer.sh build/module/META-INF/com/google/android/update-binary
	printf '#MAGISK\n' > build/module/META-INF/com/google/android/updater-script
	python3 ../../tools/strip_comments.py build/module
	cd build/module && find . -type f ! -path './META-INF/*' ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
	cd build/module && zip -r ../magisk_module.zip .

clean:
	rm -rf build

.PHONY: build clean
