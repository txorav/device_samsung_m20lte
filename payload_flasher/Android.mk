#
# Copyright (C) 2026 The AERA Recovery Project / m20lte Maintainers
# SPDX-License-Identifier: Apache-2.0
#
# Non-A/B Android 17 (A17) OTA payload.bin flasher for Samsung Galaxy M20 (m20lte).
# Installs as /system/bin/update_engine_sideload (and symlink flash-payload)
# without conflicting with AOSP's A/B-only update_engine_sideload module name.
#

LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE := a17_payload_flasher
LOCAL_MODULE_STEM := update_engine_sideload
LOCAL_MODULE_TAGS := optional
LOCAL_MODULE_CLASS := EXECUTABLES
LOCAL_MODULE_PATH := $(TARGET_RECOVERY_ROOT_OUT)/system/bin

LOCAL_SRC_FILES := \
    src/payload_parser.cpp \
    src/main.cpp

LOCAL_C_INCLUDES := \
    $(LOCAL_PATH)/include

LOCAL_CPPFLAGS := -std=c++17 -Wall -Wextra -Wno-unused-parameter -O2
LOCAL_SHARED_LIBRARIES := libc++ libcrypto

# Native in-process ZSTD decompression (Android 16/17 REPLACE_ZSTD = 14)
ifneq ($(wildcard external/zstd/Android.bp),)
    LOCAL_C_INCLUDES += external/zstd/lib
    LOCAL_STATIC_LIBRARIES += libzstd
    LOCAL_CPPFLAGS += -DHAVE_ZSTD=1
endif

# Native in-process XZ/LZMA decompression (REPLACE_XZ = 8)
ifneq ($(wildcard external/lzma/C/LzmaDec.h),)
    LOCAL_C_INCLUDES += external/lzma/C
endif
ifneq ($(wildcard external/xz-embedded/userspace/xz.h),)
    LOCAL_C_INCLUDES += external/xz-embedded/linux/include/linux
    LOCAL_STATIC_LIBRARIES += libxz
    LOCAL_CPPFLAGS += -DHAVE_XZ_EMBEDDED=1
endif

# Native in-process BZIP2 decompression (REPLACE_BZ = 1)
ifneq ($(wildcard external/bzip2/bzlib.h),)
    LOCAL_C_INCLUDES += external/bzip2
    LOCAL_STATIC_LIBRARIES += libbz
    LOCAL_CPPFLAGS += -DHAVE_BZ2=1
endif

LOCAL_CPPFLAGS += -DHAVE_OPENSSL=1

LOCAL_POST_INSTALL_CMD := ln -sf update_engine_sideload $(TARGET_RECOVERY_ROOT_OUT)/system/bin/flash-payload

include $(BUILD_EXECUTABLE)
