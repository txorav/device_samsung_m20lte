#
# Copyright (C) 2022 The OrangeFox Recovery Project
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

LOCAL_PATH := device/samsung/m20lte

# Soong namespaces
PRODUCT_SOONG_NAMESPACES += $(LOCAL_PATH)

# Fastbootd (disabled for physical eMMC partitions to save ~3.5MB ramdisk)
TW_INCLUDE_FASTBOOTD := false

# Decryption HALs (matches m20lte LineageOS 22/23/A16/A17 software Keymaster 3.0 + Gatekeeper 1.0)
PRODUCT_PACKAGES += \
	android.hardware.keymaster@3.0-service \
	android.hardware.keymaster@3.0-impl \
	libkeymaster3device \
	android.hardware.gatekeeper@1.0-service.software

# Android 17 (A17) non-A/B payload.bin flasher (/system/bin/update_engine_sideload + flash-payload) & ZSTD
PRODUCT_PACKAGES += \
	a17_payload_flasher \
	zstd

PRODUCT_PROPERTY_OVERRIDES += \
	of_hide_data_hint=1 \
	ro.orangefox.version=R12.1 \
	ro.product.device=m20lte \
	ro.hardware=exynos7904 \
	ro.boot.hardware=exynos7904 \
	ro.boot.bootdevice=13500000.dwmmc0 \
	ro.bootdevice=13500000.dwmmc0 \
	ro.frp.pst=/dev/block/platform/13500000.dwmmc0/by-name/PERSISTENT \
	persist.sys.usb.config=adb \
	sys.usb.controller=13600000.dwc3

# AERA-specific device settings
$(call inherit-product-if-exists, $(LOCAL_PATH)/aera_m20lte.mk)



