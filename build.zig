const std = @import("std");
const Build = std.Build;
const Path = Build.LazyPath;
const Optimize = std.builtin.OptimizeMode;
const pin = "1a104fcf2a2c0de57c6dc6a80e0f0838154477f6";

const Engine = struct { source: Path, sdk: Path };

fn fieldwork(b: *Build, repo: []const u8) Engine {
    // Only read the pinned tree. Fieldwork's own Zig build discovers all
    // fragment shaders here, including Grenville's custom mist volume.
    const stage =
        \\mkdir -p "$5"
        \\git -C "$1" archive "$2" | tar -xmf - -C "$5"
        \\patch -s -d "$5" -p1 < "$3"
        \\cp "$4" "$5/shaders/"
    ;
    const extract = b.addSystemCommand(&.{ "bash", "-euo", "pipefail", "-c", stage, "stage-fieldwork", repo, pin });
    extract.setName("Stage pinned Fieldwork sources");
    extract.addFileArg(b.path("engine/fieldwork.patch"));
    extract.addFileArg(b.path("shaders/ground_mist.frag"));
    const source = extract.addOutputDirectoryArg("fieldwork");

    const compile = b.addSystemCommand(&.{ b.graph.zig_exe, "build", "fieldwork", "-Doptimize=ReleaseFast", "-Dprofile=false", "-j6", "--build-file" });
    compile.setName("Build Fieldwork SDK");
    compile.addFileArg(source.path(b, "build.zig"));
    compile.addArg("-p");
    const sdk = compile.addOutputDirectoryArg("sdk");
    b.step("fieldwork", "Build the pinned Fieldwork SDK and shaders").dependOn(&compile.step);
    return .{ .source = source, .sdk = sdk };
}

const flags = &.{ "-std=gnu11", "-Wall", "-Wextra", "-Werror=implicit-function-declaration" };

fn module(b: *Build, optimize: Optimize) *Build.Module {
    return b.createModule(.{
        .target = b.graph.host,
        .optimize = optimize,
        .link_libc = true,
        .sanitize_c = .off,
    });
}

fn gameCode(b: *Build, engine: Engine, optimize: Optimize) Path {
    const m = module(b, optimize);
    m.addIncludePath(engine.sdk.path(b, "include"));
    const io = b.graph.io;
    var dir = b.build_root.handle.openDir(io, "src", .{ .iterate = true }) catch @panic("cannot open src");
    defer dir.close(io);
    var sources: std.ArrayList([]const u8) = .empty;
    var it = dir.iterate();
    while (it.next(io) catch @panic("cannot enumerate src")) |entry| {
        if (entry.kind != .file or !std.mem.endsWith(u8, entry.name, ".c")) continue;
        if (std.mem.eql(u8, entry.name, "lighting_editor.c") or std.mem.eql(u8, entry.name, "lodge.c")) continue;
        sources.append(b.allocator, b.dupe(entry.name)) catch @panic("OOM");
    }
    std.mem.sort([]const u8, sources.items, {}, struct {
        fn less(_: void, a: []const u8, c: []const u8) bool {
            return std.mem.lessThan(u8, a, c);
        }
    }.less);
    m.addCSourceFiles(.{ .root = b.path("src"), .files = sources.items, .flags = flags });
    return b.addObject(.{ .name = "game", .root_module = m }).getEmittedBin();
}

// The lighting panel, GLB authoring transaction and test driver use private editor types.
// Their layout must agree with the release SDK, even for a debug game.
fn editorCode(b: *Build, engine: Engine, optimize: Optimize, files: []const []const u8) Path {
    const m = module(b, optimize);
    m.addCMacro("NDEBUG", "1");
    m.addIncludePath(b.path("src"));
    m.addIncludePath(engine.source.path(b, "src"));
    m.addIncludePath(engine.source.path(b, "vendor/cgltf"));
    m.addIncludePath(engine.sdk.path(b, "include"));
    m.addCSourceFiles(.{ .files = files, .flags = flags });
    return b.addObject(.{ .name = std.fs.path.stem(files[0]), .root_module = m }).getEmittedBin();
}

fn executable(b: *Build, engine: Engine, optimize: Optimize, game: Path, panel: Path, testing: bool) *Build.Step.Compile {
    const name = if (testing) "editor_test" else "grenville";
    // Zig's compiler driver doesn't expose --wrap. Resolve the live F12 hooks
    // in a relocatable link with Zig's own LLD, keeping the SDK unchanged.
    const link = b.addSystemCommand(&.{ b.graph.zig_exe, "ld.lld", "-r", "--wrap=editor_event", "--wrap=editor_panel_draw" });
    link.addFileArg(game);
    link.addFileArg(panel);
    if (testing) {
        link.addArgs(&.{ "--wrap=fw_game_run", "--wrap=fw_window_capture", "--wrap=fw_pose_solve_two_bone" });
        link.addFileArg(editorCode(b, engine, optimize, &.{"tests/editor.c"}));
    }
    link.addFileArg(engine.sdk.path(b, "lib/libfieldwork_net.a"));
    link.addFileArg(engine.sdk.path(b, "lib/libfieldwork.a"));
    link.addArg("-o");
    const m = module(b, optimize);
    m.addObjectFile(link.addOutputFileArg(b.fmt("{s}.o", .{name})));
    m.addObjectFile(engine.sdk.path(b, "lib/libfieldwork_tls.a"));
    m.addObjectFile(engine.sdk.path(b, "lib/libSDL3.a"));
    m.link_libcpp = true;
    return b.addExecutable(.{ .name = name, .root_module = m });
}

fn installTree(b: *Build, source: Path, dest: []const u8) *Build.Step {
    return &b.addInstallDirectory(.{ .source_dir = source, .install_dir = .bin, .install_subdir = dest }).step;
}

fn launch(b: *Build, args: []const []const u8) *Build.Step.Run {
    const cmd = b.addSystemCommand(&.{"./grenville"});
    cmd.setCwd(.{ .cwd_relative = b.getInstallPath(.bin, "") });
    cmd.addArgs(args);
    cmd.step.dependOn(b.getInstallStep());
    return cmd;
}

fn imports(b: *Build) void {
    const source = b.option([]const u8, "unity-assets", "Original art directory for offline conversion") orelse
        b.graph.environ_map.get("UNITY_ASSETS") orelse "../BatteriesNotInvited/Assets";
    const blender = b.option([]const u8, "blender", "Blender executable for offline conversion") orelse "blender";
    for ([_]bool{ false, true }) |check| {
        const convert = b.addSystemCommand(&.{ "python3", "-B", "tools/reimport.py", source, "--blender", blender });
        convert.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
        convert.step.dependOn(b.getInstallStep());
        if (check) {
            convert.addArg("--check");
            b.step("check-import", "Verify offline imports against the installed GLBs").dependOn(&convert.step);
        } else {
            const refresh = installTree(b, b.path("assets"), "assets");
            refresh.dependOn(&convert.step);
            b.step("reimport", "Convert, validate and install the source art").dependOn(refresh);
        }
    }
}

pub fn build(b: *Build) void {
    const minimum = @import("build.zig.zon").minimum_zig_version;
    if (comptime @import("builtin").zig_version.order(std.SemanticVersion.parse(minimum) catch unreachable) == .lt)
        @compileError("Grenville requires Zig " ++ minimum ++ " or newer");
    const optimize = b.standardOptimizeOption(.{});
    const repo = b.option([]const u8, "fieldwork", "Path to the Fieldwork Git checkout") orelse
        b.graph.environ_map.get("FIELDWORK") orelse "../Fieldwork";
    const engine = fieldwork(b, repo);
    const game = gameCode(b, engine, optimize);
    const panel = editorCode(b, engine, optimize, &.{ "src/lighting_editor.c", "src/lodge.c" });
    const app = executable(b, engine, optimize, game, panel, false);
    const installed = b.addInstallArtifact(app, .{});
    const install = b.getInstallStep();
    install.dependOn(&installed.step);
    b.step("all", "Build Grenville and stage its runtime files").dependOn(install);

    const data = b.step("assets", "Stage game assets and shaders");
    for ([_][]const u8{ "assets/audio", "assets/ui", "assets/network", "shaders" }) |dir|
        data.dependOn(installTree(b, engine.sdk.path(b, "bin").path(b, dir), dir));
    data.dependOn(installTree(b, b.path("assets"), "assets"));
    // F12 authoring is available only in the source build. Link the directory
    // so an atomic save replaces the tracked map file.
    const maps = b.addSystemCommand(&.{ "ln", "-sfnT", b.pathFromRoot("maps"), b.getInstallPath(.bin, "map-source") });
    maps.step.dependOn(&installed.step);
    install.dependOn(&maps.step);
    install.dependOn(data);
    for ([_][]const u8{ "tests/net_proxy.py", "tests/net_process.py" }) |fixture|
        install.dependOn(&b.addInstallFile(engine.source.path(b, fixture), fixture).step);

    const run = launch(b, &.{});
    const solo = launch(b, &.{"--solo"});
    if (b.args) |args| {
        run.addArgs(args);
        solo.addArgs(args);
    }
    b.step("run", "Launch Grenville").dependOn(&run.step);
    b.step("solo", "Launch a solo game").dependOn(&solo.step);
    b.step("playtest", "Play through five waves headlessly").dependOn(&launch(b, &.{"--playtest"}).step);

    const rigs = b.step("test-rigs", "Validate the converted models and animations");
    rigs.dependOn(&launch(b, &.{ "--check-assets", "assets" }).step);
    const tests = b.step("test", "Check assets, both physics modes and the five-wave defense");
    tests.dependOn(rigs);
    tests.dependOn(&launch(b, &.{"--test"}).step);
    tests.dependOn(&launch(b, &.{ "--test", "--threaded" }).step);
    tests.dependOn(&launch(b, &.{"--defense"}).step);

    const driver = executable(b, engine, optimize, game, panel, true);
    const editor = b.addSystemCommand(&.{ "python3", "-B", "tests/editor.py" });
    editor.step.dependOn(install);
    editor.step.dependOn(&b.addInstallArtifact(driver, .{}).step);
    editor.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    b.step("test-editor", "Run offscreen Vulkan, animation and F12 editor tests").dependOn(&editor.step);

    const coop = b.addSystemCommand(&.{ "python3", "-B", "tests/coop.py" });
    coop.step.dependOn(install);
    coop.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    coop.addArgs(b.args orelse &.{"1"});
    b.step("test-network", "Run local co-op tests (default one guest)").dependOn(&coop.step);

    imports(b);
    const package = b.addSystemCommand(&.{ "bash", "tools/package.sh", b.getInstallPath(.bin, "") });
    package.addDirectoryArg(engine.source);
    package.addDirectoryArg(engine.sdk.path(b, "bin"));
    package.step.dependOn(install);
    b.step("package", "Validate the map and package Grenville for Linux x86-64").dependOn(&package.step);
}
