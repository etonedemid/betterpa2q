#!/usr/bin/env bash
# Build pa2q_dmic_routes.ko for the phone's 6.6.98 GKI kernel without its
# build tree (lost). Struct layouts come from GKI android15-6.6-2025-09 (KMI
# frozen; the stock vendor modules on the phone come from another Samsung
# build, S936B, and load fine for the same reason), the config from the
# phone's /proc/config.gz, and the symbol CRCs from the stock vendor modules'
# __versions tables (modcrc.py on the phone), since there is no vmlinux.symvers.
# The kernel compares only the vermagic flags when modversions is on, so the
# release string can differ.
#
# One-time tree setup (~2 GB):
#   git clone --depth 1 -b android15-6.6-2025-09 \
#       https://android.googlesource.com/kernel/common $GKI
#   ssh pa2q 'cat /proc/config.gz' | zcat > $OUT/.config
#   (cd $GKI && scripts/config --file $OUT/.config --disable WERROR \
#       --disable DEBUG_INFO_BTF --disable DEBUG_INFO_BTF_MODULES \
#       --disable DEBUG_INFO_DWARF5 --disable DEBUG_INFO_DWARF4 \
#       --disable DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT --enable DEBUG_INFO_NONE \
#       --disable MODULE_SIG_ALL --set-str MODULE_SIG_KEY "")
#   make -C $GKI O=$OUT ARCH=arm64 LLVM=1 olddefconfig modules_prepare
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$HOME/Projects/phone-pmos/src-downloads/gki-out-pa2q}

# CRCs the running kernel expects (from the vendor modules that import them).
# crc symbol module export-type namespace(empty): modpost needs all 5 fields
while read -r crc sym kind; do printf '%s\t%s\tvmlinux\t%s\t\n' "$crc" "$sym" "$kind"
done > "$here/pa2q.symvers" <<'EOF'
0x81972209 module_layout EXPORT_SYMBOL
0x92997ed8 _printk EXPORT_SYMBOL
0xf0fdf6cb __stack_chk_fail EXPORT_SYMBOL
0xdcb764ad memset EXPORT_SYMBOL
0xeeb72f4c bus_find_device EXPORT_SYMBOL_GPL
0x07c184e1 device_match_name EXPORT_SYMBOL_GPL
0xb9baaf6f platform_bus_type EXPORT_SYMBOL_GPL
0xf9565cf7 put_device EXPORT_SYMBOL_GPL
0x487ea52f snd_soc_lookup_component EXPORT_SYMBOL_GPL
0x4b221a24 snd_soc_dapm_add_routes EXPORT_SYMBOL_GPL
0xaa292bd5 snd_soc_dapm_sync EXPORT_SYMBOL_GPL
EOF

make -s -C "$OUT" M="$here" ARCH=arm64 LLVM=1 KBUILD_EXTRA_SYMBOLS="$here/pa2q.symvers" modules
ls -l "$here/pa2q_dmic_routes.ko"
