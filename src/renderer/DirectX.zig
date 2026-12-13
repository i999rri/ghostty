//! Graphics API wrapper for DirectX 11.
//! Uses a C implementation (d3d11_impl.c) for the COM-based D3D11 API.
pub const DirectX = @This();

const std = @import("std");
const Allocator = std.mem.Allocator;
const builtin = @import("builtin");
const shadertoy = @import("shadertoy.zig");
const apprt = @import("../apprt.zig");
const font = @import("../font/main.zig");
const configpkg = @import("../config.zig");
const rendererpkg = @import("../renderer.zig");
const windows = @import("../os/windows.zig");
const Renderer = rendererpkg.GenericRenderer(DirectX);

pub const GraphicsAPI = DirectX;
pub const Device = @import("directx/Device.zig");
pub const Target = @import("directx/Target.zig");
pub const Frame = @import("directx/Frame.zig");
pub const RenderPass = @import("directx/RenderPass.zig");
pub const Pipeline = @import("directx/Pipeline.zig");
const bufferpkg = @import("directx/buffer.zig");
pub const Buffer = bufferpkg.Buffer;
pub const Sampler = @import("directx/Sampler.zig");
pub const Texture = @import("directx/Texture.zig");
pub const shaders = @import("directx/shaders.zig");

pub const custom_shader_target: shadertoy.Target = .glsl;
pub const custom_shader_y_is_down = true;
pub const swap_chain_count = 2;

/// DirectX targets a scRGB swap chain (R16G16B16A16_FLOAT + sRGB
/// primaries, linear gamma) on the composition-surface path so DWM
/// color-manages output to the display. That format expects the
/// fragment shader to write linear values, so we force
/// `use_linear_blending = true` regardless of the user's
/// `alpha-blending` config. `native` (sRGB-space) blending would
/// require an extra unlinearize at the end of every fragment shader —
/// not implemented.
pub const force_linear_blending = true;

/// Called by the renderer when occlusion changes. Toggles the
/// DirectComposition visual so the GPU can stop compositing hidden surfaces.
/// Safe to call from the renderer thread.
pub fn setVisible(self: *DirectX, visible: bool) void {
    const dev = self.presentation.device orelse return;
    dx.dx_set_visible(dev, visible);
}

/// Returns the IDXGISwapChain1* for SwapChainPanel integration.
/// Returns null if no device exists. Caller does NOT own the reference.
/// The device lives only while the render thread runs, so the pointer
/// is not valid once the surface starts closing.
pub fn getSwapChain(self: *DirectX) ?*anyopaque {
    const dev = self.presentation.device orelse return null;
    return dx.dx_get_swap_chain(dev);
}

/// Called from the apprt updateSize path (main thread) to publish the
/// window size synchronously. This avoids the renderer thread needing
/// to do a cross-thread GetClientRect on the HWND. It writes only the
/// presentation's atomic, never the D3D11 device, because the device
/// is created and destroyed on the render thread. Safe from any thread.
pub fn notifyResize(self: *DirectX, w: u32, h: u32) void {
    self.presentation.storeWindowSize(w, h);
}

/// Use a native Windows render loop instead of xev.
/// xev's IOCP event loop stalls after D3D11 device creation.
pub const native_render_loop = true;

const log = std.log.scoped(.directx);

// C API from d3d11_impl.c — imported via build-system TranslateC for type safety
pub const dx = @import("d3d11-c");

alloc: std.mem.Allocator,

/// The app's render device. It outlives every surface (App.deinit frees
/// it after closing them), so borrowing it here is safe.
device: *const Device,

blending: configpkg.Config.AlphaBlending,
last_target: ?Target = null,

/// Heap-allocated runtime state for this surface's renderer.
///
/// HELP NAMING: tentative — picked because the D3D11 domain term for
/// "submit a frame to the screen" is Present, and this struct collects
/// everything needed to do that for one surface (the device that
/// produces frames, plus the callback that fires after the first Present
/// completes). If a clearer noun for "the runtime resources tied to one
/// surface's renderer thread" comes to mind, rename freely — the
/// concept and the lifetime are what matter, not the label.
///
/// Why heap-allocated:
///   1. Address stability across the value-moves of `DirectX` that
///      happen during `Renderer.init`. Buffer/Texture/Sampler instances
///      created in `FrameState.init` capture `&presentation.device` as
///      their late-binding cell pointer; `threadEnter` later writes
///      the real device pointer into that same cell on the renderer
///      thread, and every consumer sees the value through the shared
///      pointer.
///   2. Avoids `@constCast(self)` in `threadEnter`. The renderer
///      contract gives us `*const DirectX`, but we need to write the
///      device and the readiness callback when the renderer thread
///      first runs. Writing through `self.presentation.*` goes through
///      the pointer, not through the const struct, so it's spec-clean.
presentation: *Presentation = undefined,

/// HELP NAMING: see the comment on the `presentation` field above.
const Presentation = struct {
    /// The active D3D11 device for this surface. The render thread
    /// creates it in `threadEnter` and destroys it in `threadExit`, so
    /// it is null before the thread starts and after it ends.
    device: ?*dx.DxDevice = null,

    /// The window size in pixels, packed as `width << 32 | height`,
    /// or 0 if unknown. Written by the main thread (`notifyResize`)
    /// and read by the render thread (`surfaceSize`). It lives here
    /// rather than on the device so the main thread never touches a
    /// device the render thread may be destroying.
    window_size: std.atomic.Value(u64) = .init(0),

    /// "First present completed" callback. Fired exactly once:
    /// either after the renderer's first real present
    /// (drawFrameEnd), or from `DirectX.deinit` if no frame was ever
    /// presented (e.g. a surface that was created and destroyed too
    /// fast). The "first present" semantic lets the host defer making
    /// the SwapChainPanel visible until the swap chain actually has
    /// content.
    ready_cb: ?*const fn (?*anyopaque) callconv(.c) void = null,
    ready_userdata: ?*anyopaque = null,
    ready_fired: bool = false,

    /// "Swap chain state changed" callback. Fires on the renderer thread
    /// after the initial bind, after `dx_resize` (i.e. ResizeBuffers),
    /// and after a DPI change has flowed through the renderer. The host
    /// receives the IDXGISwapChain1* and can install / re-install
    /// platform-specific transforms in its own code path; ghostty does
    /// not interpret what the host does with the swap chain. This split
    /// keeps the WinUI 3 / SwapChainPanel inverse-scale workaround on
    /// the host side, leaving the renderer responsible only for "when".
    /// Only populated on the composition-surface path; the HWND path
    /// owns its DComp visual directly and has no implicit upscale to
    /// undo.
    swap_chain_changed_cb: ?*const fn (?*anyopaque, ?*anyopaque) callconv(.c) void = null,
    swap_chain_changed_userdata: ?*anyopaque = null,

    /// Set by `present` (via Frame.complete) when a full frame was
    /// drawn this drawFrame cycle; consumed by `drawFrameEnd` to decide
    /// whether to actually Present. drawFrameStart clears the backbuffer
    /// to opaque black before we know if there's anything to draw, so
    /// presenting unconditionally flashes black on every path that
    /// skips drawing (no-redraw, zero surface size, synchronized
    /// output). Renderer-thread only.
    frame_drawn: bool = false,

    fn storeWindowSize(self: *Presentation, w: u32, h: u32) void {
        self.window_size.store(packWindowSize(w, h), .release);
    }

    fn loadWindowSize(self: *const Presentation) struct { u32, u32 } {
        const v = self.window_size.load(.acquire);
        return .{ @truncate(v >> 32), @truncate(v) };
    }

    fn packWindowSize(w: u32, h: u32) u64 {
        return (@as(u64, w) << 32) | h;
    }
};

pub fn init(
    alloc: Allocator,
    device: *const Device,
    opts: rendererpkg.Options,
) !DirectX {
    log.info("initializing DirectX 11 renderer", .{});
    const presentation = try alloc.create(Presentation);
    presentation.* = .{};
    return .{
        .alloc = alloc,
        .device = device,
        .blending = opts.config.blending,
        .presentation = presentation,
    };
}

pub fn deinit(self: *DirectX) void {
    // If no frame was ever presented, fire the ready callback here so
    // the host can clean up its userdata. Without this, a tab opened
    // and immediately closed would leak whatever the host attached to
    // ready_userdata. The host's implementation should already handle
    // "fired but tab is being torn down" via its own cancel mechanism
    // (see GhosttyWin32 SwapChainAttachRequest::cancelled).
    if (!self.presentation.ready_fired) {
        self.presentation.ready_fired = true;
        if (self.presentation.ready_cb) |cb| {
            cb(self.presentation.ready_userdata);
        }
    }
    // The render thread destroys the device in threadExit. A device
    // that is still here means threadExit never ran; the render thread
    // has been joined by now, so destroying it here is still serialized.
    if (self.presentation.device) |dev| {
        log.warn("D3D11 device outlived the render thread, destroying it on deinit", .{});
        self.presentation.device = null;
        dx.dx_destroy(dev);
    }
    self.alloc.destroy(self.presentation);
    self.* = undefined;
}

pub fn threadEnter(self: *const DirectX, surface: *apprt.Surface) !void {
    if (comptime builtin.os.tag != .windows) return;

    // We never mutate `self` directly — every write goes through the
    // `presentation` pointer into heap memory, so the renderer's
    // `*const DirectX` contract holds without `@constCast`.

    // threadEnter runs once per render thread, and threadExit destroys
    // the device, so a device here means a second threadEnter without a
    // threadExit. Keep the device rather than leak it.
    if (self.presentation.device != null) return;

    const hwnd: ?*anyopaque = @ptrCast(surface.platform.windows.hwnd);
    if (hwnd == null) {
        log.err("HWND not set on surface", .{});
        return error.HWNDNotSet;
    }

    const platform = surface.platform.windows;

    // Prefer caller-provided size (e.g. SwapChainPanel ActualWidth/Height) so
    // the swap chain is created at its final size from the start. Falls back
    // to the parent HWND's client rect when not supplied. Avoids an
    // immediate ResizeBuffers on the first frame.
    const w: u32, const h: u32 = blk: {
        if (platform.initial_width > 0 and platform.initial_height > 0) {
            break :blk .{ platform.initial_width, platform.initial_height };
        }
        var rect: windows.exp.RECT = undefined;
        _ = windows.exp.user32.GetClientRect(hwnd, &rect);
        break :blk .{
            @as(u32, @intCast(@max(rect.right - rect.left, 1))),
            @as(u32, @intCast(@max(rect.bottom - rect.top, 1))),
        };
    };

    // Three creation paths, in priority order:
    //  1. composition_surface_handle: ghostty owns device+swap chain on this
    //     thread (SINGLETHREADED, matches Windows Terminal AtlasEngine).
    //     Required for stable rendering on NVIDIA with SwapChainPanel.
    //  2. d3d_device + swap_chain: caller-provided externals (legacy path).
    //  3. hwnd only: ghostty creates its own DComp visual (standalone mode).
    const used_composition_surface = platform.composition_surface_handle != null;
    const dev = if (used_composition_surface)
        dx.dx_create_for_composition_surface(platform.composition_surface_handle, self.device.adapterPtr(), self.device.shared, w, h)
    else if (platform.d3d_device != null and platform.swap_chain != null)
        dx.dx_create_from_swap_chain(platform.d3d_device, platform.swap_chain, w, h)
    else
        dx.dx_create(hwnd, self.device.adapterPtr(), self.device.shared, w, h);
    if (dev == null) return;
    self.presentation.device = dev;

    // Seed the window size unless the main thread already published a
    // newer one through notifyResize before this thread started.
    _ = self.presentation.window_size.cmpxchgStrong(
        0,
        Presentation.packWindowSize(w, h),
        .acq_rel,
        .acquire,
    );

    // Composition-surface path: stash the host's "ready" callback so we
    // can fire it once the renderer has actually presented its first
    // frame (see drawFrameEnd). Firing here at swap-chain-creation would
    // be premature — the back buffer is undefined memory until the first
    // present, so the host attaching it to a panel would briefly composite
    // garbage / transparency. By deferring, the host can wait until the
    // swap chain has displayable content before making the panel visible.
    if (used_composition_surface) {
        self.presentation.ready_cb = platform.swap_chain_ready_cb;
        self.presentation.ready_userdata = platform.swap_chain_ready_userdata;

        // Stash the swap-chain-changed callback only on the composition-
        // surface path — the HWND path uses our own DComp visual and
        // doesn't get the implicit XAML upscale that motivates this
        // callback. Fire it once now so the host can install any
        // initial transforms (e.g. an inverse-scale matrix) on the
        // freshly bound swap chain before the first present.
        self.presentation.swap_chain_changed_cb = platform.swap_chain_changed_cb;
        self.presentation.swap_chain_changed_userdata = platform.swap_chain_changed_userdata;
        self.fireSwapChainChanged();
    }
}

/// Fire the host's "swap chain state changed" callback (initial bind,
/// post-resize, post-DPI-change). No-op when the callback isn't
/// registered (HWND path, or host doesn't need the hook). Renderer
/// thread.
fn fireSwapChainChanged(self: *const DirectX) void {
    const cb = self.presentation.swap_chain_changed_cb orelse return;
    const dev = self.presentation.device orelse return;
    const sc = dx.dx_get_swap_chain(dev) orelse return;

    // The host calls DXGI on the swap chain (SetMatrixTransform) from
    // this callback, so it runs under the shared device's lock.
    dx.dx_surface_lock(dev);
    defer dx.dx_surface_unlock(dev);
    cb(sc, self.presentation.swap_chain_changed_userdata);
}

/// Destroy this surface's part of the device on its render thread.
///
/// `generic.Renderer.threadExit` has already released the swap chain
/// frames (buffers, textures, render targets) and the shaders on this
/// thread before calling us. With the shared device, dx_destroy releases
/// only the surface's swap chain and views (under the shared lock); the
/// device itself stays with `Device`. With a per-surface device it
/// destroys the device too, on the thread that created it, which keeps
/// every call on the D3D11_CREATE_DEVICE_SINGLETHREADED device on one
/// thread.
pub fn threadExit(self: *const DirectX) void {
    if (comptime builtin.os.tag != .windows) return;
    const dev = self.presentation.device orelse return;
    self.presentation.device = null;

    // dx_destroy also frees the pipelines of a per-surface device.
    dx.dx_destroy(dev);
}

/// Called by `generic.Renderer.setFontGrid` whenever the font / DPI
/// changes. The renderer itself doesn't care about the new DPI on the
/// DirectX path — the only consumer is the host, which may want to
/// re-install platform-specific transforms (e.g. a 1/CompositionScale
/// matrix) on the swap chain. We forward to `fireSwapChainChanged` so
/// the host runs the same code path used at initial bind and after
/// `dx_resize`. The `xdpi` argument is unused at this level but kept
/// for symmetry with the generic hook.
pub fn applyFontDpiToTransforms(self: *DirectX, xdpi: u16) void {
    _ = xdpi;
    if (comptime builtin.os.tag != .windows) return;
    self.fireSwapChainChanged();
}

pub fn displayRealized(self: *const DirectX) void {
    _ = self;
}

pub fn drawFrameStart(self: *DirectX) void {
    const dev = self.presentation.device orelse return;
    // Wait for DXGI to be ready for the next frame. Throttles CPU based
    // on GPU/composition pace. No-op for swap chains without waitable.
    dx.dx_wait_frame_latency(dev);

    // Every context call of the frame, up to the Present in drawFrameEnd,
    // happens under the shared device's lock. The wait above stays
    // outside it so one surface waiting for its display never blocks the
    // others. generic.Renderer always pairs this with drawFrameEnd.
    dx.dx_frame_begin(dev);
    var w: u32 = 0;
    var h: u32 = 0;
    dx.dx_get_backbuffer_size(dev, &w, &h);
    dx.dx_set_viewport(dev, w, h);
    dx.dx_bind_backbuffer(dev);
    dx.dx_set_blend_enabled(dev, false);
    dx.dx_ensure_default_sampler(dev);
    dx.dx_clear(dev, 0.0, 0.0, 0.0, 1.0);
}

pub fn drawFrameEnd(self: *DirectX) void {
    const dev = self.presentation.device orelse return;

    // Only present when a frame was actually completed this cycle
    // (Frame.complete -> present sets the flag). On the skip paths the
    // backbuffer holds only drawFrameStart's opaque-black clear;
    // presenting it would flash. Flip-model DWM keeps showing the last
    // presented frame, so skipping is correct.
    const drawn = self.presentation.frame_drawn;
    self.presentation.frame_drawn = false;

    // VSync to match SwapChainPanel/DComp composition cadence.
    // With FRAME_LATENCY_WAITABLE_OBJECT, vsync prevents tearing/flicker.
    // This also ends the frame that drawFrameStart began, so it runs
    // even when nothing is presented.
    dx.dx_frame_end(dev, drawn, true);
    if (!drawn) return;

    // First-present notification. The swap chain back buffer is undefined
    // memory until something is presented, so we wait until here — after
    // the first real frame is on screen — to tell the host its panel can
    // be made visible without flicker. Fired exactly once per surface.
    if (!self.presentation.ready_fired) {
        self.presentation.ready_fired = true;
        if (self.presentation.ready_cb) |cb| {
            cb(self.presentation.ready_userdata);
        }
    }
}

pub fn surfaceSize(self: *const DirectX) !struct { width: u32, height: u32 } {
    const dev = self.presentation.device orelse return .{ .width = 960, .height = 640 };

    // Read window size set by main thread (WM_SIZE → notifyResize).
    // Cannot call GetClientRect from renderer thread (cross-thread deadlock).
    const ww: u32, const wh: u32 = self.presentation.loadWindowSize();
    if (ww > 0 and wh > 0) {
        var bbw: u32 = 0;
        var bbh: u32 = 0;
        dx.dx_get_backbuffer_size(dev, &bbw, &bbh);
        if (bbw != ww or bbh != wh) {
            dx.dx_resize(dev, ww, wh);
            // ResizeBuffers can drop driver-level swap-chain state (some
            // drivers reset transforms set via SetMatrixTransform), so
            // give the host a chance to re-install whatever it owns.
            self.fireSwapChainChanged();
        }
        return .{ .width = ww, .height = wh };
    }

    // Fallback to backbuffer size
    var w: u32 = 0;
    var h: u32 = 0;
    dx.dx_get_backbuffer_size(dev, &w, &h);
    if (w == 0 or h == 0) return .{ .width = 960, .height = 640 };
    return .{ .width = w, .height = h };
}

pub fn initShaders(
    _: *const DirectX,
    alloc: Allocator,
    custom_shaders: []const [:0]const u8,
) !shaders.Shaders {
    var s = try shaders.Shaders.init(alloc, custom_shaders);
    s.storeSource();
    // Device objects created later in threadEnter via drawFrameStart
    return s;
}

pub fn initTarget(self: *const DirectX, width: usize, height: usize) !Target {
    return Target.init(.{
        .internal_format = if (self.blending.isLinear()) .srgba else .rgba,
        .width = width,
        .height = height,
    });
}

pub fn beginFrame(self: *DirectX, renderer: *Renderer, target: *Target) !Frame {
    _ = self;
    return Frame.begin(renderer, target);
}

pub fn present(self: *DirectX, target: Target) !void {
    self.last_target = target;
    self.presentation.frame_drawn = true;
}

pub fn initAtlasTexture(self: *const DirectX, atlas: anytype) !Texture {
    const format: Texture.Options.Format = switch (atlas.format) {
        .grayscale => .red,
        .bgra => .bgra,
        else => @panic("unsupported atlas format for DirectX texture"),
    };
    // The texture starts empty, as it does for Metal and OpenGL: the
    // atlas is uploaded by syncAtlasTexture on the first frame that
    // draws from it. SwapChain.init asks for a 1x1 placeholder with
    // `data = undefined`, so the data must not be read here.
    return Texture.init(
        .{ .device_cell = &self.presentation.device, .format = format },
        atlas.size,
        atlas.size,
        null,
    );
}

pub fn initTexture(self: *const DirectX, opts: anytype) !Texture {
    return Texture.init(.{ .device_cell = &self.presentation.device }, opts.width, opts.height, opts.data);
}

pub inline fn bufferOptions(self: DirectX) bufferpkg.Options {
    return .{ .device_cell = &self.presentation.device, .target = .array, .usage = .dynamic_draw };
}

pub inline fn uniformBufferOptions(self: DirectX) bufferpkg.Options {
    return .{ .device_cell = &self.presentation.device, .target = .uniform, .usage = .dynamic_draw };
}

pub inline fn fgBufferOptions(self: DirectX) bufferpkg.Options {
    // In D3D11, foreground cell data is used as vertex buffer (per-instance)
    return .{ .device_cell = &self.presentation.device, .target = .array, .usage = .dynamic_draw };
}

pub inline fn bgBufferOptions(self: DirectX) bufferpkg.Options {
    return .{ .device_cell = &self.presentation.device, .target = .shader_storage, .usage = .dynamic_draw };
}

pub inline fn bgImageBufferOptions(self: DirectX) bufferpkg.Options {
    return .{ .device_cell = &self.presentation.device, .target = .array, .usage = .dynamic_draw };
}

pub inline fn imageBufferOptions(self: DirectX) bufferpkg.Options {
    return .{ .device_cell = &self.presentation.device, .target = .array, .usage = .dynamic_draw };
}

pub inline fn imageTextureOptions(self: DirectX, format: anytype, linear: bool) Texture.Options {
    _ = format;
    _ = linear;
    return .{ .device_cell = &self.presentation.device };
}

pub inline fn textureOptions(self: DirectX) Texture.Options {
    return .{ .device_cell = &self.presentation.device };
}

pub inline fn samplerOptions(self: DirectX) Sampler.Options {
    return .{ .device_cell = &self.presentation.device };
}
