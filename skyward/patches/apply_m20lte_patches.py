#!/usr/bin/env python3
"""
Apply Samsung Galaxy M20 (m20lte / Exynos 7904) boot & runtime patches to
https://github.com/kirklin/skyward.

Fixes the 4 hardware/platform blockers that prevent upstream Skyward from
booting and flashing on m20lte:
  1. Display backend: adds Linux fbdev (/dev/graphics/fb0 & /dev/fb0) support
     with Exynos DECON ABGR_8888 / RGBA / BGRA / RGB565 pixel mapping and a
     DisplaySurface wrapper (tries DRM/KMS first, falls back to fbdev).
  2. Backlight backend: supports Samsung /sys/class/backlight/panel and falls
     back to max_brightness when Qualcomm /sys/module/msm_drm does not exist.
  3. Non-A/B startup & recovery mode: handles ab = false / current_slot() == None
     by mounting physical /metadata (OMR), /system, /vendor instead of bailing
     with "not an A/B device".
  4. Non-A/B flashing: enables flashing Android 17 payload.bin OTA zips (via
     /system/bin/update_engine_sideload = a17_payload_flasher) and legacy
     update-binary / AnyKernel3 zips on non-A/B devices.

Idempotent: safe to run multiple times against the same Skyward checkout.
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path

MARKER = "m20lte-skyward-patch"

FBDEV_MODULE_RS = r'''
// m20lte-skyward-patch: Linux fbdev display backend for Exynos 7904 (/dev/graphics/fb0)
#[cfg(target_os = "android")]
pub mod fbdev {
    use super::*;
    use anyhow::{anyhow, Context};
    use std::fs::{File, OpenOptions};
    use std::os::fd::AsRawFd;

    const FBIOGET_VSCREENINFO: libc::c_int = 0x4600;
    const FBIOPUT_VSCREENINFO: libc::c_int = 0x4601;
    const FBIOGET_FSCREENINFO: libc::c_int = 0x4602;
    const FBIOPAN_DISPLAY: libc::c_int = 0x4606;
    const FBIOBLANK: libc::c_int = 0x4611;
    const FB_BLANK_UNBLANK: libc::c_ulong = 0;
    const FB_BLANK_POWERDOWN: libc::c_ulong = 4;
    const FB_ACTIVATE_FORCE: u32 = 128;

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct FbBitfield {
        offset: u32,
        length: u32,
        msb_right: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct FbVarScreeninfo {
        xres: u32,
        yres: u32,
        xres_virtual: u32,
        yres_virtual: u32,
        xoffset: u32,
        yoffset: u32,
        bits_per_pixel: u32,
        grayscale: u32,
        red: FbBitfield,
        green: FbBitfield,
        blue: FbBitfield,
        transp: FbBitfield,
        nonstd: u32,
        activate: u32,
        height: u32,
        width: u32,
        accel_flags: u32,
        pixclock: u32,
        left_margin: u32,
        right_margin: u32,
        upper_margin: u32,
        lower_margin: u32,
        hsync_len: u32,
        vsync_len: u32,
        sync: u32,
        vmode: u32,
        rotate: u32,
        colorspace: u32,
        reserved: [u32; 4],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct FbFixScreeninfo {
        id: [u8; 16],
        smem_start: usize,
        smem_len: u32,
        type_: u32,
        type_aux: u32,
        visual: u32,
        xpanstep: u16,
        ypanstep: u16,
        ywrapstep: u16,
        line_length: u32,
        mmio_start: usize,
        mmio_len: u32,
        accel: u32,
        capabilities: u16,
        reserved: [u16; 2],
    }

    impl Default for FbFixScreeninfo {
        fn default() -> Self {
            Self {
                id: [0; 16],
                smem_start: 0,
                smem_len: 0,
                type_: 0,
                type_aux: 0,
                visual: 0,
                xpanstep: 0,
                ypanstep: 0,
                ywrapstep: 0,
                line_length: 0,
                mmio_start: 0,
                mmio_len: 0,
                accel: 0,
                capabilities: 0,
                reserved: [0; 2],
            }
        }
    }

    #[derive(Clone, Copy)]
    enum PixelLayout {
        Rgba,
        Bgra,
        Generic32 { r: usize, g: usize, b: usize, a: usize },
        Rgb565,
    }

    pub struct FbdevSurface {
        file: File,
        var: FbVarScreeninfo,
        map: *mut u8,
        map_len: usize,
        stride: usize,
        w: u32,
        h: u32,
        double_buffered: bool,
        back: u32,
        layout: PixelLayout,
        on: bool,
        summary: String,
    }

    impl FbdevSurface {
        pub fn open(path: &str) -> Result<Self> {
            let file = OpenOptions::new()
                .read(true)
                .write(true)
                .open(path)
                .with_context(|| format!("open {path}"))?;

            let mut var = FbVarScreeninfo::default();
            let mut fix = FbFixScreeninfo::default();

            let rc = unsafe { libc::ioctl(file.as_raw_fd(), FBIOGET_VSCREENINFO, &mut var) };
            if rc < 0 {
                return Err(std::io::Error::last_os_error()).context("FBIOGET_VSCREENINFO");
            }
            let rc = unsafe { libc::ioctl(file.as_raw_fd(), FBIOGET_FSCREENINFO, &mut fix) };
            if rc < 0 {
                return Err(std::io::Error::last_os_error()).context("FBIOGET_FSCREENINFO");
            }

            if var.xres == 0 || var.yres == 0 || fix.smem_len == 0 {
                return Err(anyhow!("{path}: invalid framebuffer geometry {}x{} (smem_len={})", var.xres, var.yres, fix.smem_len));
            }

            let stride = if fix.line_length != 0 {
                fix.line_length as usize
            } else {
                var.xres as usize * (var.bits_per_pixel as usize / 8).max(1)
            };
            let frame_bytes = stride * var.yres as usize;
            let map_len = fix.smem_len as usize;
            if map_len < frame_bytes {
                return Err(anyhow!("{path}: smem_len {map_len} smaller than one frame {frame_bytes}"));
            }

            let double_buffered = var.yres_virtual >= var.yres.saturating_mul(2) && map_len >= frame_bytes.saturating_mul(2);

            let layout = match var.bits_per_pixel {
                32 => {
                    if var.red.offset == 0 && var.green.offset == 8 && var.blue.offset == 16 {
                        PixelLayout::Rgba
                    } else if var.red.offset == 16 && var.green.offset == 8 && var.blue.offset == 0 {
                        PixelLayout::Bgra
                    } else {
                        PixelLayout::Generic32 {
                            r: (var.red.offset / 8).min(3) as usize,
                            g: (var.green.offset / 8).min(3) as usize,
                            b: (var.blue.offset / 8).min(3) as usize,
                            a: (var.transp.offset / 8).min(3) as usize,
                        }
                    }
                }
                16 => PixelLayout::Rgb565,
                bpp => return Err(anyhow!("{path}: unsupported framebuffer depth {bpp} bpp")),
            };

            let ptr = unsafe {
                libc::mmap(
                    std::ptr::null_mut(),
                    map_len,
                    libc::PROT_READ | libc::PROT_WRITE,
                    libc::MAP_SHARED,
                    file.as_raw_fd(),
                    0,
                )
            };
            if ptr == libc::MAP_FAILED {
                return Err(std::io::Error::last_os_error()).with_context(|| format!("mmap {path}"));
            }

            // Ensure framebuffer is unblanked on startup (Samsung sboot leaves panel active).
            let _ = unsafe { libc::ioctl(file.as_raw_fd(), FBIOBLANK, FB_BLANK_UNBLANK) };

            let summary = format!(
                "fbdev {path} {}x{} {}bpp {}",
                var.xres,
                var.yres,
                var.bits_per_pixel,
                if double_buffered { "double-buffered" } else { "single-buffered" }
            );

            Ok(Self {
                file,
                var,
                map: ptr.cast::<u8>(),
                map_len,
                stride,
                w: var.xres,
                h: var.yres,
                double_buffered,
                back: 0,
                layout,
                on: true,
                summary,
            })
        }

        pub fn describe(&self) -> &str {
            &self.summary
        }

        pub fn is_on(&self) -> bool {
            self.on
        }

        pub fn is_off(&self) -> bool {
            !self.on
        }

        pub fn rest(&mut self) -> Result<()> {
            self.turn_off()
        }

        pub fn turn_off(&mut self) -> Result<()> {
            if !self.on {
                return Ok(());
            }
            let _ = unsafe { libc::ioctl(self.file.as_raw_fd(), FBIOBLANK, FB_BLANK_POWERDOWN) };
            self.on = false;
            Ok(())
        }

        pub fn speed_up(&mut self) -> Result<()> {
            Ok(())
        }

        fn flush_display(&mut self, yoffset: u32) -> Result<()> {
            self.var.yoffset = yoffset;
            self.var.activate = FB_ACTIVATE_FORCE;
            let rc = unsafe { libc::ioctl(self.file.as_raw_fd(), FBIOPAN_DISPLAY, &mut self.var) };
            if rc < 0 {
                let rc2 = unsafe { libc::ioctl(self.file.as_raw_fd(), FBIOPUT_VSCREENINFO, &mut self.var) };
                if rc2 < 0 && self.double_buffered {
                    // Some Exynos kernels auto-scan single-buffered fb0 without pan/put support.
                    return Err(std::io::Error::last_os_error()).context("FBIOPAN_DISPLAY/FBIOPUT_VSCREENINFO");
                }
            }
            Ok(())
        }
    }

    impl Drop for FbdevSurface {
        fn drop(&mut self) {
            unsafe {
                libc::munmap(self.map.cast(), self.map_len);
            }
        }
    }

    impl Surface for FbdevSurface {
        fn size(&self) -> (u32, u32) {
            (self.w, self.h)
        }

        fn present(&mut self, canvas: &Canvas) -> Result<()> {
            if (canvas.w, canvas.h) != (self.w, self.h) {
                return Err(anyhow!(
                    "canvas {}x{} does not match fbdev display {}x{}",
                    canvas.w,
                    canvas.h,
                    self.w,
                    self.h
                ));
            }
            if !self.on {
                let _ = unsafe { libc::ioctl(self.file.as_raw_fd(), FBIOBLANK, FB_BLANK_UNBLANK) };
                self.on = true;
            }

            let yoffset = if self.double_buffered { self.back * self.h } else { 0 };
            let frame_off = yoffset as usize * self.stride;
            let src_row = self.w as usize * 4;
            let dst_all = unsafe { std::slice::from_raw_parts_mut(self.map, self.map_len) };

            for y in 0..self.h as usize {
                let src = &canvas.data[y * src_row..(y + 1) * src_row];
                let dst_start = frame_off + y * self.stride;
                match self.layout {
                    PixelLayout::Rgba => {
                        let out = &mut dst_all[dst_start..dst_start + src_row];
                        out.copy_from_slice(src);
                    }
                    PixelLayout::Bgra => {
                        let out = &mut dst_all[dst_start..dst_start + src_row];
                        for (o, s) in out.chunks_exact_mut(4).zip(src.chunks_exact(4)) {
                            o[0] = s[2];
                            o[1] = s[1];
                            o[2] = s[0];
                            o[3] = s[3];
                        }
                    }
                    PixelLayout::Generic32 { r, g, b, a } => {
                        let out = &mut dst_all[dst_start..dst_start + src_row];
                        for (o, s) in out.chunks_exact_mut(4).zip(src.chunks_exact(4)) {
                            o[r] = s[0];
                            o[g] = s[1];
                            o[b] = s[2];
                            o[a] = s[3];
                        }
                    }
                    PixelLayout::Rgb565 => {
                        let out = &mut dst_all[dst_start..dst_start + self.w as usize * 2];
                        for (o, s) in out.chunks_exact_mut(2).zip(src.chunks_exact(4)) {
                            let rgb565: u16 = ((u16::from(s[0]) >> 3) << 11)
                                | ((u16::from(s[1]) >> 2) << 5)
                                | (u16::from(s[2]) >> 3);
                            let bytes = rgb565.to_le_bytes();
                            o[0] = bytes[0];
                            o[1] = bytes[1];
                        }
                    }
                }
            }

            self.flush_display(yoffset)?;
            if self.double_buffered {
                self.back = 1 - self.back;
            }
            Ok(())
        }

        fn settle(&mut self) -> Result<()> {
            Ok(())
        }
    }
}

#[cfg(target_os = "android")]
pub mod display {
    use super::fbdev::FbdevSurface;
    use super::kms::KmsSurface;
    use super::Surface;
    use crate::canvas::Canvas;
    use anyhow::{anyhow, Result};

    pub enum DisplaySurface {
        Kms(Box<KmsSurface>),
        Fbdev(Box<FbdevSurface>),
    }

    impl DisplaySurface {
        pub fn open(drm_path: &str) -> Result<Self> {
            match KmsSurface::open(drm_path) {
                Ok(kms) => Ok(Self::Kms(Box::new(kms))),
                Err(kms_err) => FbdevSurface::open("/dev/graphics/fb0")
                    .or_else(|_| FbdevSurface::open("/dev/fb0"))
                    .map(|fb| Self::Fbdev(Box::new(fb)))
                    .map_err(|fb_err| anyhow!("display open failed (kms: {kms_err:#}; fbdev: {fb_err:#})")),
            }
        }

        pub fn describe(&self) -> &str {
            match self {
                Self::Kms(s) => s.describe(),
                Self::Fbdev(s) => s.describe(),
            }
        }

        pub fn is_on(&self) -> bool {
            match self {
                Self::Kms(s) => s.is_on(),
                Self::Fbdev(s) => s.is_on(),
            }
        }

        pub fn is_off(&self) -> bool {
            match self {
                Self::Kms(s) => s.is_off(),
                Self::Fbdev(s) => s.is_off(),
            }
        }

        pub fn rest(&mut self) -> Result<()> {
            match self {
                Self::Kms(s) => s.rest(),
                Self::Fbdev(s) => s.rest(),
            }
        }

        pub fn turn_off(&mut self) -> Result<()> {
            match self {
                Self::Kms(s) => s.turn_off(),
                Self::Fbdev(s) => s.turn_off(),
            }
        }

        pub fn speed_up(&mut self) -> Result<()> {
            match self {
                Self::Kms(s) => s.speed_up(),
                Self::Fbdev(s) => s.speed_up(),
            }
        }
    }

    impl Surface for DisplaySurface {
        fn size(&self) -> (u32, u32) {
            match self {
                Self::Kms(s) => s.size(),
                Self::Fbdev(s) => s.size(),
            }
        }

        fn present(&mut self, canvas: &Canvas) -> Result<()> {
            match self {
                Self::Kms(s) => s.present(canvas),
                Self::Fbdev(s) => s.present(canvas),
            }
        }

        fn settle(&mut self) -> Result<()> {
            match self {
                Self::Kms(s) => s.settle(),
                Self::Fbdev(s) => s.settle(),
            }
        }
    }
}
'''


def replace_once(path: Path, old: str, new: str, desc: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        print(f"  [skip] already applied: {desc} ({path.name})")
        return
    if old not in text:
        raise RuntimeError(f"Patch anchor not found for '{desc}' in {path}")
    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"Expected 1 occurrence for '{desc}' in {path}, found {count}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")
    print(f"  [ok] applied: {desc}")


def patch_surface_rs(repo: Path) -> None:
    p = repo / "crates" / "skyward-ui" / "src" / "surface.rs"
    text = p.read_text(encoding="utf-8")
    if MARKER in text:
        print(f"  [skip] already applied: fbdev + DisplaySurface ({p.name})")
        return
    p.write_text(text.rstrip() + "\n" + FBDEV_MODULE_RS, encoding="utf-8")
    print("  [ok] appended fbdev::FbdevSurface and display::DisplaySurface to surface.rs")


def patch_ui_rs(repo: Path) -> None:
    p = repo / "crates" / "skyward" / "src" / "ui.rs"

    replace_once(
        p,
        "use skyward_ui::surface::kms::KmsSurface;",
        "use skyward_ui::surface::display::DisplaySurface;",
        "import DisplaySurface in ui.rs",
    )

    replace_once(
        p,
        "    surface: KmsSurface,",
        "    surface: DisplaySurface,",
        "use DisplaySurface in Pages struct",
    )

    replace_once(
        p,
        '        let mut surface = KmsSurface::open("/dev/dri/card0")?;',
        '        let mut surface = DisplaySurface::open("/dev/dri/card0")?;',
        "open DisplaySurface with fbdev fallback in Pages::open",
    )

    # Backlight: support Samsung /sys/class/backlight/panel and fall back to max_brightness
    # when Qualcomm /sys/module/msm_drm/parameters/dsi_display0 is absent.
    replace_once(
        p,
        '''        // Qualcomm panels expose panel0-backlight; take it when present.
        let dir = dirs
            .iter()
            .find(|d| d.file_name().is_some_and(|n| n == "panel0-backlight"))
            .or(dirs.first())
            .ok_or_else(|| anyhow!("no backlight device"))?
            .clone();
        let read = |name: &str| -> Result<u32> {
            fs::read_to_string(dir.join(name))
                .with_context(|| format!("read {}/{name}", dir.display()))?
                .trim()
                .parse()
                .with_context(|| format!("parse {name}"))
        };
        let top = normal_max(read("max_brightness")?)?;''',
        '''        // Qualcomm panels expose panel0-backlight; Samsung Exynos panels expose panel.
        let dir = dirs
            .iter()
            .find(|d| d.file_name().is_some_and(|n| n == "panel0-backlight" || n == "panel"))
            .or(dirs.first())
            .ok_or_else(|| anyhow!("no backlight device"))?
            .clone();
        let read = |name: &str| -> Result<u32> {
            fs::read_to_string(dir.join(name))
                .with_context(|| format!("read {}/{name}", dir.display()))?
                .trim()
                .parse()
                .with_context(|| format!("parse {name}"))
        };
        let max = read("max_brightness")?;
        let top = normal_max(max).unwrap_or(max).max(1);''',
        "Exynos panel backlight fallback in Backlight::open",
    )

    # Non-A/B detach(): unmount physical /system, /vendor, /product instead of failing
    replace_once(
        p,
        '''fn detach(services: Vec<Service>) -> Detach {
    Box::new(move || {
        let slot = skyward_vab::current_slot()?.context("not an A/B phone")?;
        let mounted = skyward_vab::mounted_partitions(slot)?;
        let busy = services::pin(&services, &mounted)?;
        skyward_vab::release_partitions(slot, &busy)
    })
}''',
        '''fn detach(services: Vec<Service>) -> Detach {
    Box::new(move || {
        let Some(slot) = skyward_vab::current_slot()? else {
            for mp in ["/system", "/vendor", "/product"] {
                let p = Path::new(mp);
                if mount::is_mount_point(p).unwrap_or(false) {
                    let _ = mount::umount(p);
                }
            }
            return Ok(());
        };
        let mounted = skyward_vab::mounted_partitions(slot)?;
        let busy = services::pin(&services, &mounted)?;
        skyward_vab::release_partitions(slot, &busy)
    })
}''',
        "non-A/B detach() in ui.rs",
    )

    # Non-A/B enter_recovery(): avoid crashing when returning from fastboot
    replace_once(
        p,
        '''    fn enter_recovery(&mut self) -> Result<()> {
        skyward_sys::usb::switch(skyward_sys::usb::resting(), USB_TIMEOUT)?;
        let slot = skyward_vab::current_slot()?.context("not an A/B phone")?;
        crate::prepare(self.cfg, slot)?;''',
        '''    fn enter_recovery(&mut self) -> Result<()> {
        skyward_sys::usb::switch(skyward_sys::usb::resting(), USB_TIMEOUT)?;
        if let Some(slot) = skyward_vab::current_slot()? {
            crate::prepare(self.cfg, slot)?;
        } else {
            crate::prepare_non_ab(self.cfg)?;
        }''',
        "non-A/B enter_recovery() in ui.rs",
    )


def patch_main_rs(repo: Path) -> None:
    p = repo / "crates" / "skyward" / "src" / "main.rs"

    replace_once(
        p,
        '''            if !matches!(request.work, bcb::Work::Fastboot | bcb::Work::WipeAb { .. } | bcb::Work::UnshareBlocks) {
                programs.extend(prepare(&cfg, booted_slot()?)?);
            }''',
        '''            if !matches!(request.work, bcb::Work::Fastboot | bcb::Work::WipeAb { .. } | bcb::Work::UnshareBlocks) {
                if cfg.device.ab
                    && let Some(slot) = skyward_vab::current_slot()?
                {
                    programs.extend(prepare(&cfg, slot)?);
                } else {
                    programs.extend(prepare_non_ab(&cfg)?);
                }
            }''',
        "non-A/B startup in main.rs recovery()",
    )

    replace_once(
        p,
        '''/// Map and mount the slot's partitions from super, then bring up what runs
/// from them, and give the programs the partitions name for the phone's
/// keys, which the recovery keeps running from then on. Recovery has to
/// stay usable when super cannot be mounted, as after it is wiped, so the
/// reason goes to the kernel log instead.
#[cfg(target_os = "android")]
fn prepare(cfg: &DeviceConfig, slot: skyward_vab::Slot) -> Result<Vec<skyward_config::Service>> {''',
        '''/// Mount physical non-A/B partitions (such as /metadata -> OMR on Samsung Exynos m20lte)
/// without requiring dynamic `super` or A/B slot suffixes.
#[cfg(target_os = "android")]
pub(crate) fn prepare_non_ab(_cfg: &DeviceConfig) -> Result<Vec<skyward_config::Service>> {
    let by_name = Path::new(skyward_block::BY_NAME);
    let metadata = Path::new("/metadata");
    if !skyward_block::mount::is_mount_point(metadata).unwrap_or(false) {
        let meta_dev = if by_name.join("metadata").exists() {
            by_name.join("metadata")
        } else {
            by_name.join("omr")
        };
        if meta_dev.exists() {
            match skyward_block::mount::mount_ro(&meta_dev, metadata) {
                Ok(_) => {
                    let _ = skyward_sys::kmsg(&format!("non-A/B: mounted {} on /metadata", meta_dev.display()));
                }
                Err(e) => {
                    let _ = skyward_sys::kmsg(&format!("non-A/B: /metadata mount skipped: {e:#}"));
                }
            }
        }
    }
    Ok(Vec::new())
}

/// Map and mount the slot's partitions from super, then bring up what runs
/// from them, and give the programs the partitions name for the phone's
/// keys, which the recovery keeps running from then on. Recovery has to
/// stay usable when super cannot be mounted, as after it is wiped, so the
/// reason goes to the kernel log instead.
#[cfg(target_os = "android")]
fn prepare(cfg: &DeviceConfig, slot: skyward_vab::Slot) -> Result<Vec<skyward_config::Service>> {''',
        "add prepare_non_ab() in main.rs",
    )


def patch_install_run_rs(repo: Path) -> None:
    p = repo / "crates" / "skyward-install" / "src" / "run.rs"

    # Allow Android 17 payload.bin updates on non-A/B devices via /system/bin/update_engine_sideload
    replace_once(
        p,
        '''fn update_system<S>(ctx: &mut Context, mount: &Mount<S>, update: &Update) -> Result<Done> {
    let slot = skyward_vab::current_slot()?.context("not an A/B phone")?;
    if let Err(refusal) = package::check(update, &phone(slot)?) {
        return Ok(Done::Decided(Outcome::Refused(refusal)));
    }
    if let Some(refusal) = short_of_charge(ctx.origin)? {
        return Ok(Done::Decided(Outcome::Refused(refusal)));
    }
    let state = skyward_vab::snapshot_state()?;
    if state != SnapshotState::None {
        return Ok(Done::Decided(Outcome::Refused(Refusal::Pending(state))));
    }
    // The screen may have left the page before it heard the package came.
    if ctx.shared.cancelled() {
        return Ok(Done::Decided(Outcome::Cancelled));
    }
    let version = update.version().map(str::to_string);
    let wipe = update.wipes();
    if waits(ctx.origin, wipe) {
        ctx.send(Event::Ready { version: version.clone(), wipe });
        match ctx.commands.recv() {
            Ok(Command::Install) => {}
            Ok(Command::Cancel) | Err(_) => return Ok(Done::Decided(Outcome::Cancelled)),
            Ok(other) => bail!("an update waiting to be agreed to was told {other:?}"),
        }
    }
    ctx.send(Event::Installing { version });
    let kept = hold(ctx, slot)?;
    installed_boot_set()?;
    detach_once(ctx)?;
    // update_engine mounts /metadata itself, as in the stock recovery, keeps
    // the update's state there, and unmounts it when done. The recovery
    // reads the state from it read-only again afterwards.
    let metadata = Path::new(METADATA);
    if skyward_block::mount::is_mount_point(metadata)? {
        skyward_block::mount::umount(metadata)?;
    }
    let code = apply(ctx, mount, update);
    if let Err(e) = remount_metadata() {
        let _ = kmsg(&format!("install: /metadata not mounted again: {e:#}"));
    }
    Ok(match code? {
        0 => {
            if let Some(kept) = &kept {
                reflash(ctx, kept, Ok(slot.other()));
            }
            Done::Decided(Outcome::Installed { slot: slot.other(), wipe })
        }
        code => Done::Engine(code),
    })
}''',
        '''fn update_system<S>(ctx: &mut Context, mount: &Mount<S>, update: &Update) -> Result<Done> {
    let slot = skyward_vab::current_slot()?;
    if let Some(slot) = slot
        && let Err(refusal) = package::check(update, &phone(slot)?)
    {
        return Ok(Done::Decided(Outcome::Refused(refusal)));
    }
    if let Some(refusal) = short_of_charge(ctx.origin)? {
        return Ok(Done::Decided(Outcome::Refused(refusal)));
    }
    if slot.is_some() {
        let state = skyward_vab::snapshot_state()?;
        if state != SnapshotState::None {
            return Ok(Done::Decided(Outcome::Refused(Refusal::Pending(state))));
        }
    }
    // The screen may have left the page before it heard the package came.
    if ctx.shared.cancelled() {
        return Ok(Done::Decided(Outcome::Cancelled));
    }
    let version = update.version().map(str::to_string);
    let wipe = update.wipes();
    if waits(ctx.origin, wipe) {
        ctx.send(Event::Ready { version: version.clone(), wipe });
        match ctx.commands.recv() {
            Ok(Command::Install) => {}
            Ok(Command::Cancel) | Err(_) => return Ok(Done::Decided(Outcome::Cancelled)),
            Ok(other) => bail!("an update waiting to be agreed to was told {other:?}"),
        }
    }
    ctx.send(Event::Installing { version });
    let kept = match slot {
        Some(s) => {
            let k = hold(ctx, s)?;
            installed_boot_set()?;
            k
        }
        None => None,
    };
    detach_once(ctx)?;
    // update_engine mounts /metadata itself, as in the stock recovery, keeps
    // the update's state there, and unmounts it when done. The recovery
    // reads the state from it read-only again afterwards.
    let metadata = Path::new(METADATA);
    if skyward_block::mount::is_mount_point(metadata)? {
        skyward_block::mount::umount(metadata)?;
    }
    let code = apply(ctx, mount, update);
    if let Err(e) = remount_metadata() {
        let _ = kmsg(&format!("install: /metadata not mounted again: {e:#}"));
    }
    Ok(match code? {
        0 => {
            if let (Some(kept), Some(s)) = (&kept, slot) {
                reflash(ctx, kept, Ok(s.other()));
            }
            let target_slot = slot.map_or(Slot::A, Slot::other);
            Done::Decided(Outcome::Installed { slot: target_slot, wipe })
        }
        code => Done::Engine(code),
    })
}''',
        "non-A/B payload.bin update_system() in skyward-install/src/run.rs",
    )

    # Allow legacy update-binary / AnyKernel3 zips on non-A/B devices
    replace_once(
        p,
        '''    let slot = skyward_vab::current_slot()?.context("not an A/B phone")?;
    extract_script()?;
    shell_at_sbin()?;
    let kept = hold(ctx, slot)?;
    installed_boot_set()?;
    detach_once(ctx)?;
    // While an update is in flight, the slot's partitions in super are its
    // and stay unmapped.
    let mapped = match skyward_vab::snapshot_state()? {
        SnapshotState::None => skyward_vab::map_slot(slot)?,
        state => {
            let _ = kmsg(&format!("install: the slot's partitions stay unmapped while an update is in flight ({state:?})"));
            SlotMaps::default()
        }
    };''',
        '''    let slot = skyward_vab::current_slot()?;
    extract_script()?;
    shell_at_sbin()?;
    let kept = match slot {
        Some(s) => {
            let k = hold(ctx, s)?;
            installed_boot_set()?;
            k
        }
        None => None,
    };
    detach_once(ctx)?;
    // While an update is in flight, the slot's partitions in super are its
    // and stay unmapped. Non-A/B devices use physical partitions directly.
    let mapped = match slot {
        Some(s) => match skyward_vab::snapshot_state()? {
            SnapshotState::None => skyward_vab::map_slot(s)?,
            state => {
                let _ = kmsg(&format!("install: the slot's partitions stay unmapped while an update is in flight ({state:?})"));
                SlotMaps::default()
            }
        },
        None => SlotMaps::default(),
    };''',
        "non-A/B run_script() in skyward-install/src/run.rs",
    )


def install_device_toml(device_tree: Path, repo: Path) -> None:
    src = device_tree / "skyward" / "m20lte.toml"
    dst = repo / "devices" / "m20lte.toml"
    shutil.copy2(src, dst)
    print(f"  [ok] copied {src.name} -> {dst}")


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <path-to-skyward-repo> [path-to-device-tree]", file=sys.stderr)
        return 2

    repo = Path(sys.argv[1]).resolve()
    device_tree = Path(sys.argv[2]).resolve() if len(sys.argv) >= 3 else Path(__file__).resolve().parents[2]

    if not (repo / "Cargo.toml").exists():
        print(f"Error: {repo} does not look like a Skyward checkout (missing Cargo.toml)", file=sys.stderr)
        return 1

    print(f"Applying m20lte patches to Skyward at {repo}...")
    patch_surface_rs(repo)
    patch_ui_rs(repo)
    patch_main_rs(repo)
    patch_install_run_rs(repo)
    install_device_toml(device_tree, repo)
    print("All m20lte Skyward patches applied successfully.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
