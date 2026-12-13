//! The DirectX render device.
//!
//! This holds the GPU adapter and the D3D11 device that every surface
//! renders with. The device is created once for the app, the way Metal
//! shares its MTLDevice. Each surface keeps only its own swap chain,
//! composition binding, frame latency waitable and render target view
//! (see `DirectX.threadEnter`).
//!
//! A D3D11 device has a single immediate context, which only one thread
//! may use at a time, and DXGI calls such as Present must not run while
//! another thread uses it. Every surface renders on its own thread, so
//! the shared device carries a lock. A surface waits on its frame
//! latency waitable outside the lock, then holds the lock only while it
//! records its frame and presents. Compared with one device per surface
//! this saves about 38 NVIDIA driver threads, 14 MB of private memory
//! and 7 MB of video memory per surface, and opening or closing a
//! surface no longer creates or ends those threads.
//!
//! Setting the environment variable GHOSTTY_D3D11_DEVICE=per-surface
//! switches back to one device per surface, as before. The same happens
//! if the shared device cannot be created.
const Device = @This();

const std = @import("std");
const Allocator = std.mem.Allocator;
const dx = @import("../DirectX.zig").dx;

const log = std.log.scoped(.directx);

/// Options used when creating the DirectX device.
/// There are currently no options.
pub const Options = struct {};

/// The adapter that the devices are created on, or null if DXGI
/// reported none. With null, D3D11 picks its default adapter.
adapter: ?dx.DxAdapter,

/// The device every surface shares, or null when surfaces create their
/// own (GHOSTTY_D3D11_DEVICE=per-surface, or creation failed).
shared: ?*dx.DxShared,

pub fn init(alloc: Allocator, options: Options) !*Device {
    _ = options;
    const self = try alloc.create(Device);
    self.* = .{ .adapter = queryAdapter(), .shared = null };
    self.shared = createShared(self.adapterPtr());
    return self;
}

/// Called after every surface is gone (App.deinit), so no render thread
/// still uses the shared device.
pub fn deinit(self: *Device, alloc: Allocator) void {
    if (self.shared) |shared| dx.dx_shared_destroy(shared);
    alloc.destroy(self);
}

fn createShared(adapter: ?*const dx.DxAdapter) ?*dx.DxShared {
    if (dx.dx_shared_disabled()) {
        log.info("GHOSTTY_D3D11_DEVICE=per-surface, each surface creates its own D3D11 device", .{});
        return null;
    }

    const shared = dx.dx_shared_create(adapter) orelse {
        log.warn("could not create the shared D3D11 device, each surface creates its own", .{});
        return null;
    };
    log.info("surfaces share one D3D11 device", .{});
    return shared;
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
