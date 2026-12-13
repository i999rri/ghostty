//! The DirectX render device.
//!
//! This holds the GPU adapter that every surface renders on. It is
//! chosen once for the app, the way the OpenGL renderer shares one EGL
//! display. Each surface still creates its own ID3D11Device on this
//! adapter, on its own render thread (see `DirectX.threadEnter`).
//!
//! The ID3D11Device is per surface because a D3D11 device has a single
//! immediate context. Only one thread may use that context at a time,
//! and DXGI expects Present to run on that same thread. Every surface
//! renders and presents on its own thread. One shared device would
//! make all of them take one lock for a whole frame, including the
//! Present that blocks for vsync. Metal can share its device because
//! each renderer gets its own command queue, and D3D11 has no
//! equivalent.
const Device = @This();

const std = @import("std");
const Allocator = std.mem.Allocator;
const dx = @import("../DirectX.zig").dx;

const log = std.log.scoped(.directx);

/// Options used when creating the DirectX device.
/// There are currently no options.
pub const Options = struct {};

/// The adapter that surfaces create their devices on, or null if DXGI
/// reported none. With null, each surface falls back to the adapter
/// D3D11 picks by default.
adapter: ?dx.DxAdapter,

pub fn init(alloc: Allocator, options: Options) !*Device {
    _ = options;
    const self = try alloc.create(Device);
    self.* = .{ .adapter = queryAdapter() };
    return self;
}

pub fn deinit(self: *Device, alloc: Allocator) void {
    alloc.destroy(self);
}

/// The adapter to pass to the dx_create_* functions.
pub fn adapterPtr(self: *const Device) ?*const dx.DxAdapter {
    if (self.adapter) |*adapter| return adapter;
    return null;
}

fn queryAdapter() ?dx.DxAdapter {
    var adapter: dx.DxAdapter = undefined;
    if (!dx.dx_query_default_adapter(&adapter)) {
        log.warn("DXGI reported no adapter, surfaces will use the D3D11 default", .{});
        return null;
    }

    log.info("D3D11 adapter description={s} vendor=0x{x} device=0x{x} vram_mib={d}", .{
        std.mem.sliceTo(&adapter.description, 0),
        adapter.vendor_id,
        adapter.device_id,
        adapter.dedicated_video_memory / (1024 * 1024),
    });
    return adapter;
}
