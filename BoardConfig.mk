#
# Copyright (C) 2017 The Android Open Source Project
# Copyright (C) 2018-2021 The OrangeFox Recovery Project
# Copyright (C) 2024-2026 The AERA Recovery Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

DEVICE_PATH := device/samsung/m20lte

# Architecture
TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-a
TARGET_CPU_ABI := arm64-v8a
TARGET_CPU_ABI2 :=
TARGET_CPU_VARIANT := cortex-a53
TARGET_CPU_VARIANT_RUNTIME := cortex-a53

TARGET_2ND_ARCH := arm
TARGET_2ND_ARCH_VARIANT := armv8-a
TARGET_2ND_CPU_ABI := armeabi-v7a
TARGET_2ND_CPU_ABI2 := armeabi
TARGET_2ND_CPU_VARIANT := cortex-a53
TARGET_2ND_CPU_VARIANT_RUNTIME := cortex-a53

TARGET_USES_64_BIT_BINDER := true
TARGET_SUPPORTS_64_BIT_APPS := true

# Build
ALLOW_MISSING_DEPENDENCIES := true
BUILD_BROKEN_DUP_RULES := true
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true
BUILD_BROKEN_MISSING_REQUIRED_MODULES := true
BUILD_BROKEN_NINJA_USES_ENV_VARS += RTIC_MPGEN
BUILD_BROKEN_PLUGIN_VALIDATION := soong-libaosprecovery_defaults soong-libguitwrp_defaults soong-libminuitwrp_defaults soong-vold_defaults

# Bootloader
TARGET_BOOTLOADER_BOARD_NAME := universal7904
TARGET_NO_BOOTLOADER := true

# Kernel
TARGET_PREBUILT_KERNEL := $(DEVICE_PATH)/prebuilt/Image.gz
TARGET_PREBUILT_DT := $(DEVICE_PATH)/prebuilt/dt.img
BOARD_KERNEL_BASE := 0x10000000
BOARD_KERNEL_PAGESIZE := 2048
BOARD_RAMDISK_OFFSET := 0x01000000
BOARD_KERNEL_TAGS_OFFSET := 0x00000100
BOARD_MKBOOTIMG_ARGS += --ramdisk_offset $(BOARD_RAMDISK_OFFSET)
BOARD_MKBOOTIMG_ARGS += --tags_offset $(BOARD_KERNEL_TAGS_OFFSET)
BOARD_MKBOOTIMG_ARGS += --dt $(TARGET_PREBUILT_DT)
BOARD_KERNEL_IMAGE_NAME := Image.gz
BOARD_KERNEL_CMDLINE := androidboot.hardware=exynos7904 androidboot.bootdevice=13500000.dwmmc0

# File systems
BOARD_HAS_LARGE_FILESYSTEM := true
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true

# Partitions
BOARD_FLASH_BLOCK_SIZE := 131072
BOARD_RECOVERYIMAGE_PARTITION_SIZE := 39845888
BOARD_BOOTIMAGE_PARTITION_SIZE := 33554432
BOARD_CACHEIMAGE_PARTITION_SIZE := 157286400
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 3565158400
BOARD_VENDORIMAGE_PARTITION_SIZE   := 452984832

# Platform
TARGET_BOARD_PLATFORM := universal7904

# Metadata
BOARD_USES_METADATA_PARTITION := true

# Treble
TARGET_COPY_OUT_VENDOR := vendor

# System as root (Galaxy M20 is a System-as-Root SAR device)
BOARD_BUILD_SYSTEM_ROOT_IMAGE := true
BOARD_SUPPRESS_SECURE_ERASE := true
TARGET_RECOVERY_FSTAB := $(DEVICE_PATH)/recovery/root/system/etc/recovery.fstab

# Recovery
BOARD_HAS_DOWNLOAD_MODE := true
AERA_HAS_DOWNLOAD_MODE := 1
TARGET_RECOVERY_PIXEL_FORMAT := ABGR_8888
RECOVERY_SDCARD_ON_DATA := true

# Encryption & SPL
PLATFORM_SECURITY_PATCH := 2127-12-31
VENDOR_SECURITY_PATCH := $(PLATFORM_SECURITY_PATCH)
PLATFORM_VERSION := 99.87.36
PLATFORM_VERSION_LAST_STABLE := $(PLATFORM_VERSION)

# Compression (required to fit 38 MiB physical RECOVERY partition)
LZMA_RAMDISK_TARGETS := recovery
BOARD_RAMDISK_USE_XZ := true

# Crypto (m20lte LineageOS 22/23/A16/A17 FBE + /metadata on OMR + soft Keymaster 3.0 / Gatekeeper 1.0)
TW_INCLUDE_CRYPTO := true
TW_INCLUDE_CRYPTO_FBE := true
TW_INCLUDE_FBE_METADATA_DECRYPT := true
TW_USE_FSCRYPT_POLICY := 2
AERA_INCLUDE_CRYPTO := true
AERA_INCLUDE_CRYPTO_FBE := true
AERA_INCLUDE_FBE_METADATA_DECRYPT := true
AERA_USE_FSCRYPT_POLICY := 2

# Relink software Keymaster 3.0 & Gatekeeper 1.0 HAL services into recovery ramdisk
TW_RECOVERY_ADDITIONAL_RELINK_VENDOR_HW_BINARY_FILES += \
    $(TARGET_OUT_VENDOR_EXECUTABLES)/hw/android.hardware.keymaster@3.0-service \
    $(TARGET_OUT_VENDOR_EXECUTABLES)/hw/android.hardware.gatekeeper@1.0-service.software
AERA_RECOVERY_ADDITIONAL_RELINK_VENDOR_HW_BINARY_FILES += \
    $(TARGET_OUT_VENDOR_EXECUTABLES)/hw/android.hardware.keymaster@3.0-service \
    $(TARGET_OUT_VENDOR_EXECUTABLES)/hw/android.hardware.gatekeeper@1.0-service.software

# TWRP & AERA build flags
TW_THEME := portrait_hdpi
AERA_THEME := portrait_hdpi
AERA_UI_ADAPTIVE_RESOLUTION := true
AERA_SCREEN_W := 1080
AERA_SCREEN_H := 2340
TW_BRIGHTNESS_PATH := /sys/class/backlight/panel/brightness
AERA_BRIGHTNESS_PATH := /sys/class/backlight/panel/brightness
TW_EXCLUDE_DEFAULT_USB_INIT := true
AERA_EXCLUDE_DEFAULT_USB_INIT := true
TW_EXTRA_LANGUAGES := false
AERA_EXTRA_LANGUAGES := false
TW_DEFAULT_LANGUAGE := en
AERA_DEFAULT_LANGUAGE := en
TW_INCLUDE_NTFS_3G := false
AERA_INCLUDE_NTFS_3G := false
TW_INPUT_BLACKLIST := hbtp_vm
AERA_INPUT_BLACKLIST := hbtp_vm
TW_MAX_BRIGHTNESS := 255
AERA_MAX_BRIGHTNESS := 255
TW_DEFAULT_BRIGHTNESS := 162
AERA_DEFAULT_BRIGHTNESS := 162
TW_SCREEN_BLANK_ON_BOOT := true
AERA_SCREEN_BLANK_ON_BOOT := true
TW_INCLUDE_FUSE_EXFAT := true
AERA_INCLUDE_FUSE_EXFAT := true
TW_INCLUDE_FUSE_NTFS := false
AERA_INCLUDE_FUSE_NTFS := false

# Tools & Android 17 ZSTD payload support
TW_INCLUDE_ZSTD := true
AERA_INCLUDE_ZSTD := true
AERA_INCLUDE_LIBRESETPROP := true
AERA_INCLUDE_RESETPROP := true
AERA_INCLUDE_REPACKTOOLS := true

# Debug (kept off to preserve 38 MiB recovery partition headroom)
TWRP_INCLUDE_LOGCAT := false
AERA_INCLUDE_LOGCAT := false
TARGET_USES_LOGD := false


