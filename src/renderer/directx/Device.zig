//! The DirectX render device.
//!
//! The app-scoped device holds no state for now. Each surface still
//! creates its own D3D11 device on its render thread (see
//! `DirectX.threadEnter`), because tearing down one surface must not
//! invalidate pipelines and textures that other surfaces still use.
const Device = @This();

const std = @import("std");
const Allocator = std.mem.Allocator;

/// Options used when creating the DirectX device.
pub const Options = struct {};

pub fn init(alloc: Allocator, options: Options) !*Device {
    _ = options;
    return try alloc.create(Device);
}

pub fn deinit(self: *Device, alloc: Allocator) void {
    alloc.destroy(self);
}
