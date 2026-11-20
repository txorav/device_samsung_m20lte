#!/usr/bin/env bash
# Pack a Samsung Galaxy M20 (m20lte / Exynos 7904) bootable Skyward recovery image
# using Header v0 + Exynos dt.img + XZ-compressed ramdisk + SEANDROIDENFORCE trailer,
# plus Samsung Odin .tar/.tar.md5 and AnyKernel3 flashable zip.
#
# Usage:
#   pack_m20lte_recovery.sh \
#     --skyward-repo <dir> \
#     --skyward-bin <path> \
#     --system-init <path> \
#     --base-recovery <recovery.img or unpacked ramdisk dir> \
#     --out-dir <dir> \
#     [--payload-flasher <path>] \
#     [--device-tree <dir>] \
#     [--version <str>]

set -euo pipefail

SKYWARD_REPO=""
SKYWARD_BIN=""
SYSTEM_INIT=""
BASE_RECOVERY=""
OUT_DIR=""
PAYLOAD_FLASHER=""
DEVICE_TREE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="m20lte"

while [ $# -gt 0 ]; do
  case "$1" in
    --skyward-repo)    SKYWARD_REPO="$2"; shift 2 ;;
    --skyward-bin)     SKYWARD_BIN="$2"; shift 2 ;;
    --system-init)     SYSTEM_INIT="$2"; shift 2 ;;
    --base-recovery)   BASE_RECOVERY="$2"; shift 2 ;;
    --out-dir)         OUT_DIR="$2"; shift 2 ;;
    --payload-flasher) PAYLOAD_FLASHER="$2"; shift 2 ;;
    --device-tree)     DEVICE_TREE="$2"; shift 2 ;;
    --version)         VERSION="$2"; shift 2 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

for req in SKYWARD_REPO SKYWARD_BIN SYSTEM_INIT BASE_RECOVERY OUT_DIR; do
  if [ -z "${!req}" ]; then
    echo "Error: missing required argument for ${req}" >&2
    exit 2
  fi
done

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"
WORK_DIR="$(mktemp -d /tmp/skyward_m20lte_pack.XXXXXX)"
trap 'rm -rf "$WORK_DIR"' EXIT

RAMDISK_DIR="$WORK_DIR/ramdisk"
mkdir -p "$RAMDISK_DIR"

echo "=== [1/6] Preparing base ramdisk from ${BASE_RECOVERY} ==="
KERNEL_IMG="${DEVICE_TREE}/prebuilt/Image.gz"
DT_IMG="${DEVICE_TREE}/prebuilt/dt.img"

if [ -d "$BASE_RECOVERY" ]; then
  cp -a "$BASE_RECOVERY"/. "$RAMDISK_DIR"/
elif [ -f "$BASE_RECOVERY" ]; then
  # Unpack Android boot/recovery image (Header v0/v1/v2) using Python (no external unpackbootimg needed)
  python3 - "$BASE_RECOVERY" "$WORK_DIR" <<'PYEOF'
import struct, sys
from pathlib import Path

img_path = Path(sys.argv[1])
work = Path(sys.argv[2])
data = img_path.read_bytes()

if data[:8] != b"ANDROID!":
    raise SystemExit(f"{img_path} does not start with ANDROID! magic")

(kernel_size, _kaddr, ramdisk_size, _raddr, second_size, _saddr,
 _taddr, page_size, header_ver_or_dt) = struct.unpack_from("<9I", data, 8)

def align(n, p):
    return ((n + p - 1) // p) * p

off = page_size
kernel = data[off : off + kernel_size]
off += align(kernel_size, page_size)
ramdisk = data[off : off + ramdisk_size]
off += align(ramdisk_size, page_size)
off += align(second_size, page_size)
# On Samsung Header v0, field 9 (offset 40) is dt_size (not header_version)
dt = b""
if header_ver_or_dt > 16:
    dt = data[off : off + header_ver_or_dt]

(work / "base_kernel").write_bytes(kernel)
(work / "base_ramdisk").write_bytes(ramdisk)
if dt:
    (work / "base_dt.img").write_bytes(dt)
print(f"Unpacked {img_path.name}: kernel={len(kernel)}B ramdisk={len(ramdisk)}B dt={len(dt)}B page_size={page_size}")
PYEOF

  if [ ! -f "$KERNEL_IMG" ] && [ -s "$WORK_DIR/base_kernel" ]; then
    KERNEL_IMG="$WORK_DIR/base_kernel"
  fi
  if [ ! -f "$DT_IMG" ] && [ -s "$WORK_DIR/base_dt.img" ]; then
    DT_IMG="$WORK_DIR/base_dt.img"
  fi

  # Detect ramdisk compression (XZ, LZMA, GZIP, LZ4) and extract cpio
  MAGIC_HEX="$(od -An -tx1 -N6 "$WORK_DIR/base_ramdisk" | tr -d ' \n')"
  echo "Base ramdisk magic: ${MAGIC_HEX}"
  (
    cd "$RAMDISK_DIR"
    case "$MAGIC_HEX" in
      fd377a585a00*) xz -dc "$WORK_DIR/base_ramdisk" | cpio -idmu --no-absolute-filenames ;;
      1f8b*)         gzip -dc "$WORK_DIR/base_ramdisk" | cpio -idmu --no-absolute-filenames ;;
      5d0000*)       lzma -dc "$WORK_DIR/base_ramdisk" | cpio -idmu --no-absolute-filenames ;;
      02214c18*|04224d18*) lz4 -dc "$WORK_DIR/base_ramdisk" | cpio -idmu --no-absolute-filenames ;;
      303730373031*) cpio -idmu --no-absolute-filenames < "$WORK_DIR/base_ramdisk" ;;
      *) echo "Error: unrecognized ramdisk compression magic ${MAGIC_HEX}" >&2; exit 1 ;;
    esac
  )
else
  echo "Error: base recovery not found: ${BASE_RECOVERY}" >&2
  exit 1
fi

if [ ! -f "$KERNEL_IMG" ]; then
  echo "Error: kernel image not found (neither prebuilt/Image.gz nor unpacked base_kernel)" >&2
  exit 1
fi
if [ ! -f "$DT_IMG" ]; then
  echo "Error: Exynos dt.img not found (neither prebuilt/dt.img nor unpacked base_dt.img)" >&2
  exit 1
fi

echo "=== [2/6] Stripping legacy custom recovery assets & installing Skyward ==="
rm -rf "$RAMDISK_DIR/twres" "$RAMDISK_DIR/FFiles" "$RAMDISK_DIR/sbin/fox"* \
       "$RAMDISK_DIR/system/bin/foxd" "$RAMDISK_DIR/system/bin/foxwifi" \
       "$RAMDISK_DIR/system/bin/app_process"

mkdir -p "$RAMDISK_DIR/skyward" \
         "$RAMDISK_DIR/system/bin" \
         "$RAMDISK_DIR/system/etc/init" \
         "$RAMDISK_DIR/etc" \
         "$RAMDISK_DIR/vendor/etc/vintf/manifest" \
         "$RAMDISK_DIR/metadata"

install -m 0755 "$SKYWARD_BIN" "$RAMDISK_DIR/system/bin/recovery"
# If base ramdisk's init.rc invokes /sbin/recovery, point it at /system/bin/recovery
if [ -e "$RAMDISK_DIR/sbin/recovery" ] || [ -L "$RAMDISK_DIR/sbin/recovery" ]; then
  ln -sf ../system/bin/recovery "$RAMDISK_DIR/sbin/recovery"
fi

# Skyward built-in multicall helper symlinks
for cmd in 7za avbctl resetprop unzip zstd; do
  ln -sf recovery "$RAMDISK_DIR/system/bin/${cmd}"
done

install -m 0755 "$SYSTEM_INIT" "$RAMDISK_DIR/skyward/system-init"
install -m 0644 "${DEVICE_TREE}/skyward/m20lte.toml" "$RAMDISK_DIR/skyward/device.toml"
install -m 0644 "${SKYWARD_REPO}/resources/fonts/MiSansVF.ttf" "$RAMDISK_DIR/skyward/MiSansVF.ttf"
install -m 0644 "${SKYWARD_REPO}/resources/fonts/KirkMono-Regular.ttf" "$RAMDISK_DIR/skyward/KirkMono-Regular.ttf"
install -m 0644 "${SKYWARD_REPO}/resources/fonts/KirkMono-OFL.txt" "$RAMDISK_DIR/skyward/KirkMono-OFL.txt"

if [ ! -f "$RAMDISK_DIR/system/etc/task_profiles.json" ] && [ -f "${SKYWARD_REPO}/crates/skyward-pack/src/task_profiles.json" ]; then
  install -m 0644 "${SKYWARD_REPO}/crates/skyward-pack/src/task_profiles.json" "$RAMDISK_DIR/system/etc/task_profiles.json"
fi
if [ -f "${SKYWARD_REPO}/crates/skyward-pack/src/mtp.rc" ]; then
  install -m 0644 "${SKYWARD_REPO}/crates/skyward-pack/src/mtp.rc" "$RAMDISK_DIR/system/etc/init/skyward-mtp.rc"
fi

echo "=== [3/6] Installing m20lte init/fstab/VINTF & Android 17 payload flasher ==="
install -m 0644 "${DEVICE_TREE}/recovery/root/init.recovery.exynos7904.rc" "$RAMDISK_DIR/init.recovery.exynos7904.rc"
install -m 0644 "${DEVICE_TREE}/recovery/root/init.recovery.usb.rc" "$RAMDISK_DIR/init.recovery.usb.rc"
install -m 0644 "${DEVICE_TREE}/recovery/root/etc/recovery.fstab" "$RAMDISK_DIR/etc/recovery.fstab"
install -m 0644 "${DEVICE_TREE}/recovery/root/system/etc/recovery.fstab" "$RAMDISK_DIR/system/etc/recovery.fstab"

if [ -d "${DEVICE_TREE}/recovery/root/vendor/etc/vintf/manifest" ]; then
  cp -a "${DEVICE_TREE}/recovery/root/vendor/etc/vintf/manifest/." "$RAMDISK_DIR/vendor/etc/vintf/manifest/"
fi

if [ -n "$PAYLOAD_FLASHER" ] && [ -f "$PAYLOAD_FLASHER" ]; then
  install -m 0755 "$PAYLOAD_FLASHER" "$RAMDISK_DIR/system/bin/update_engine_sideload"
  ln -sf update_engine_sideload "$RAMDISK_DIR/system/bin/flash-payload"
fi

# Ensure Skyward properties & adb root/unauthenticated access on unlocked m20lte
for propfile in "$RAMDISK_DIR/prop.default" "$RAMDISK_DIR/default.prop"; do
  if [ -f "$propfile" ]; then
    sed -i '/^ro\.secure=/d;/^ro\.adb\.secure=/d;/^ro\.debuggable=/d;/^ro\.ota\.allow_downgrade=/d;/^ro\.product\.device=/d' "$propfile"
    cat >> "$propfile" <<'PROPEOF'

ro.product.device=m20lte
ro.secure=0
ro.adb.secure=0
ro.debuggable=1
ro.ota.allow_downgrade=true
PROPEOF
  fi
done

echo "=== [4/6] Compressing ramdisk with XZ/LZMA ==="
RAMDISK_XZ="$WORK_DIR/ramdisk.cpio.xz"
(
  cd "$RAMDISK_DIR"
  find . -mindepth 1 | LC_ALL=C sort | cpio -o -H newc --owner 0:0 2>/dev/null \
    | xz --check=crc32 --lzma2=dict=16MiB -9 -T0 > "$RAMDISK_XZ"
)
echo "Compressed ramdisk size: $(stat -c%s "$RAMDISK_XZ") bytes"

echo "=== [5/6] Building Samsung Exynos 7904 Header v0 recovery.img ==="
OUT_IMG="$OUT_DIR/recovery.img"
python3 - "$KERNEL_IMG" "$RAMDISK_XZ" "$DT_IMG" "$OUT_IMG" <<'PYEOF'
import hashlib, struct, sys
from pathlib import Path

kernel = Path(sys.argv[1]).read_bytes()
ramdisk = Path(sys.argv[2]).read_bytes()
dt = Path(sys.argv[3]).read_bytes()
out_path = Path(sys.argv[4])

BASE = 0x10000000
PAGE_SIZE = 2048
KERNEL_ADDR = BASE + 0x00008000
RAMDISK_ADDR = BASE + 0x01000000 if ramdisk else 0
SECOND_ADDR = 0
TAGS_ADDR = BASE + 0x00000100
CMDLINE = b"androidboot.hardware=exynos7904 androidboot.bootdevice=13500000.dwmmc0"
# os_version 16.0.0 => (16 << 14), os_patch_level 2026-01 => ((2026 - 2000) << 4) | 1
OS_VER_PATCH = (((16 << 14) | (0 << 7) | 0) << 11) | (((2026 - 2000) << 4) | 1)

def pad(data: bytes, page: int = PAGE_SIZE) -> bytes:
    rem = len(data) % page
    return data if rem == 0 else data + b"\x00" * (page - rem)

sha = hashlib.sha1()
for blob in (kernel, ramdisk, b"", dt):
    sha.update(blob)
    sha.update(struct.pack("<I", len(blob)))
digest = sha.digest() + b"\x00" * (32 - 20)

header = struct.pack(
    "<8s10I16s512s32s1024s",
    b"ANDROID!",
    len(kernel),
    KERNEL_ADDR,
    len(ramdisk),
    RAMDISK_ADDR,
    0,
    SECOND_ADDR,
    TAGS_ADDR,
    PAGE_SIZE,
    len(dt),          # Samsung Exynos Header v0 stores dt_size at offset 40
    OS_VER_PATCH,
    b"",              # board name (16 bytes)
    CMDLINE[:512],    # cmdline (512 bytes)
    digest,           # SHA-1 id padded to 32 bytes
    b"",              # extra_cmdline (1024 bytes)
)

img = pad(header) + pad(kernel) + pad(ramdisk) + pad(dt) + b"SEANDROIDENFORCE"
out_path.write_bytes(img)
print(f"Packed Samsung Header v0 image: kernel={len(kernel)}B ramdisk={len(ramdisk)}B dt={len(dt)}B total={len(img)}B")
PYEOF

MAX_SIZE=39845888
IMG_SIZE="$(stat -c%s "$OUT_IMG")"
echo "Final Skyward recovery.img size: ${IMG_SIZE} / ${MAX_SIZE} bytes"
if [ "$IMG_SIZE" -gt "$MAX_SIZE" ]; then
  echo "Error: recovery.img (${IMG_SIZE} bytes) exceeds m20lte 38 MiB partition limit (${MAX_SIZE} bytes)!" >&2
  exit 1
fi

echo "=== [6/6] Packaging Odin tar, checksums & AnyKernel3 zip ==="
(
  cd "$OUT_DIR"
  tar -H ustar -c recovery.img > recovery.tar
  cp -f recovery.tar recovery.tar.md5
  md5sum -t recovery.tar.md5 >> recovery.tar.md5
  md5sum recovery.img > recovery.img.md5
  sha256sum recovery.img > recovery.img.sha256
)

if [ -f "${DEVICE_TREE}/scripts/make_anykernel3.sh" ]; then
  bash "${DEVICE_TREE}/scripts/make_anykernel3.sh" \
    "$OUT_DIR" \
    "Skyward Recovery (${VERSION})" \
    "Skyward-${VERSION}-m20lte-AnyKernel3.zip"
fi

ls -lh "$OUT_DIR"
