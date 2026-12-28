const std = @import("std");
const Build = std.Build;
const Path = Build.LazyPath;
const Optimize = std.builtin.OptimizeMode;

const Engine = struct { source: Path, sdk: Path, check: *Build.Step, analyze: *Build.Step };

fn fieldwork(b: *Build, repo: []const u8, optimize: Optimize) Engine {
    const source: Path = .{ .cwd_relative = b.pathFromRoot(repo) };
    const analyze = b.step("analyze", "Check Grenville and its test drivers with the Fieldwork static analyzer");
    const prebuilt = b.option([]const u8, "fieldwork-sdk", "Use this prebuilt Fieldwork engine directory");
    if (prebuilt == null and b.graph.host.result.os.tag == .linux) {
        // Let Fieldwork track its own sources. Keep its install private to
        // this build so another client cannot replace our headers mid-link.
        const sdk = b.addSystemCommand(&.{
            b.graph.zig_exe,                                "build",     "-j4",      "-Dsample=false",
            b.fmt("-Doptimize={s}", .{@tagName(optimize)}), "fieldwork", "--prefix",
        });
        sdk.setName("Build Linux Fieldwork SDK");
        sdk.setCwd(source);
        sdk.has_side_effects = true;
        const prefix = sdk.addOutputDirectoryArg("fieldwork");
        return .{ .source = source, .sdk = prefix.path(b, "engine"), .check = &sdk.step, .analyze = analyze };
    }
    const sdk: Path = if (prebuilt) |prefix|
        .{ .cwd_relative = b.pathFromRoot(prefix) }
    else
        source.path(b, "zig-out/engine");
    const check = b.step("fieldwork-files", "Check the prebuilt Fieldwork files");
    // A launcher-only build can have assets without the SDK libraries.
    for ([_][]const u8{
        "lib/libfieldwork.a",
        "lib/libfieldwork_net.a",
        "lib/libfieldwork_tls.a",
        "lib/libSDL3.a",
        "include/fieldwork/game.h",
        "include/fieldwork/surface_layer.h",
        "include/fieldwork/ragdoll.h",
        "include/fieldwork/editor_ragdoll.h",
        "include/fieldwork/interaction.h",
        "include/fieldwork/ik.h",
        "include/fieldwork/features.h",
        "include/fieldwork/map_file.h",
        "include/fieldwork/replay.h",
        "include/fieldwork/network.h",
        "include/fieldwork/players.h",
        "include/fieldwork/lobby.h",
        "include/fieldwork/nullability.h",
        "include/fieldwork/match_replay.h",
        "include/fieldwork/fw_volume.glsl",
        "include/fieldwork/fw_sun.glsl",
        "include/fieldwork/fw_skylight.glsl",
        "include/SDL3/SDL.h",
        if (b.graph.host.result.os.tag == .macos) "bin/shaders/scene.frag.msl" else "bin/shaders/scene.frag.spv",
        if (b.graph.host.result.os.tag == .macos) "bin/shaders/shadow_fade.frag.msl" else "bin/shaders/shadow_fade.frag.spv",
        "bin/assets/audio",
        "bin/assets/ui",
    }) |file| {
        const path = sdk.path(b, file).getPath(b);
        std.Io.Dir.accessAbsolute(b.graph.io, path, .{ .read = true }) catch |err| {
            check.dependOn(&b.addFail(b.fmt(
                "Fieldwork SDK is missing or incomplete ({s}: {s}).\nRun `zig build fieldwork` in {s}, then rebuild Grenville.",
                .{ path, @errorName(err), source.getPath(b) },
            )).step);
            break;
        };
    }
    return .{ .source = source, .sdk = sdk, .check = check, .analyze = analyze };
}

fn groundMist(b: *Build, engine: Engine) *Build.Step {
    const includes = engine.sdk.path(b, "include/fieldwork");
    const shaders = engine.source.path(b, "shaders");
    const source = b.path("shaders/ground_mist.frag");
    if (b.graph.host.result.os.tag == .macos) {
        // Use Fieldwork's own SPIRV-Cross bindings for SDL GPU texture and buffer slots.
        const tool = b.addSystemCommand(&.{ b.graph.zig_exe, "build", "-j4", "-Dshaders-only=true", "-Dclient=true", "--prefix" });
        tool.setCwd(engine.source);
        tool.step.dependOn(engine.check);
        tool.has_side_effects = true; // Let the engine's build graph check its own inputs.
        const prefix = tool.addOutputDirectoryArg("shader-tool");
        const compile = Build.Step.Run.create(b, "Compile Grenville ground mist for Metal");
        compile.addFileArg(prefix.path(b, "bin/fieldwork-shader"));
        compile.addFileArg(source);
        const msl = compile.addOutputFileArg("ground_mist.frag.msl");
        compile.addArg("--depfile");
        _ = compile.addDepFileOutputArg("includes.d");
        compile.addDirectoryArg(shaders);
        compile.addDirectoryArg(includes);
        return &b.addInstallBinFile(msl, "shaders/ground_mist.frag.msl").step;
    }
    const glslc = b.findProgram(&.{"glslc"}, &.{engine.source.path(b, ".sdk/bin").getPath(b)}) catch {
        const fail = b.addFail("Grenville needs glslc for ground_mist.frag. Install glslc on PATH or provide Fieldwork's .sdk/bin/glslc.");
        fail.step.dependOn(engine.check);
        return &fail.step;
    };
    const compile = b.addSystemCommand(&.{glslc});
    compile.setName("Compile Grenville ground mist");
    compile.step.dependOn(engine.check);
    compile.addPrefixedDirectoryArg("-I", includes);
    compile.addPrefixedDirectoryArg("-I", shaders);
    for ([_][]const u8{ "fw_volume.glsl", "fw_sun.glsl", "fw_skylight.glsl" }) |file|
        compile.addFileInput(includes.path(b, file));
    compile.addFileInput(shaders.path(b, "volume_noise.glsl"));
    compile.addFileArg(source);
    compile.addArg("-o");
    const spv = compile.addOutputFileArg("ground_mist.frag.spv");
    return &b.addInstallBinFile(spv, "shaders/ground_mist.frag.spv").step;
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

// Keep production and test call sites separate. The test driver calls the
// original SDK functions, so neither executable needs linker interposition.
fn object(b: *Build, engine: Engine, optimize: Optimize, path: []const u8, testing: bool) Path {
    const m = module(b, optimize);
    const driver = std.mem.startsWith(u8, path, "tests/");
    if (driver) m.addIncludePath(b.path("src"));
    m.addIncludePath(engine.sdk.path(b, "include"));
    if (testing and !driver) {
        m.addCMacro("fw_game_run_on_display", "test_run_on_display");
        m.addCMacro("fw_window_capture", "test_window_capture");
        m.addCMacro("fw_net_session_stats", "test_net_stats");
        m.addCMacro("fw_pose_solve_two_bone", "test_solve_two_bone");
    }
    m.addCSourceFile(.{ .file = b.path(path), .flags = flags });
    // Check each game source once, plus the separate test drivers.
    if (!testing or driver) {
        const run = b.addSystemCommand(&.{ "python3", "-B" });
        run.addFileArg(engine.sdk.path(b, "tools/analyze.py"));
        run.addArgs(&.{ "-MMD", "-MT", "analysis", "-MF" });
        _ = run.addDepFileOutputArg("analysis.d");
        if (driver) run.addPrefixedDirectoryArg("-I", b.path("src"));
        run.addPrefixedDirectoryArg("-I", engine.sdk.path(b, "include"));
        run.addArgs(flags);
        run.addFileArg(b.path(path));
        run.setName(b.fmt("Analyze {s}", .{path}));
        run.step.dependOn(engine.check);
        engine.analyze.dependOn(&run.step);
    }
    const obj = b.addObject(.{ .name = std.fs.path.stem(path), .root_module = m });
    obj.step.dependOn(engine.check);
    return obj.getEmittedBin();
}

fn gameCode(b: *Build, engine: Engine, optimize: Optimize, testing: bool) []const Path {
    var dir = b.build_root.handle.openDir(b.graph.io, "src", .{ .iterate = true }) catch @panic("cannot open src");
    defer dir.close(b.graph.io);
    var sources: std.ArrayList([]const u8) = .empty;
    var it = dir.iterate();
    while (it.next(b.graph.io) catch @panic("cannot enumerate src")) |entry| {
        if (entry.kind == .file and std.mem.endsWith(u8, entry.name, ".c"))
            sources.append(b.allocator, b.fmt("src/{s}", .{entry.name})) catch @panic("OOM");
    }
    // The headless --test and --check-assets commands exercise the production rig.
    sources.append(b.allocator, "tests/ragdoll.c") catch @panic("OOM");
    std.mem.sort([]const u8, sources.items, {}, struct {
        fn less(_: void, a: []const u8, c: []const u8) bool {
            return std.mem.lessThan(u8, a, c);
        }
    }.less);
    const objects = b.allocator.alloc(Path, sources.items.len) catch @panic("OOM");
    for (sources.items, 0..) |path, i| objects[i] = object(b, engine, optimize, path, testing);
    return objects;
}

fn executable(b: *Build, engine: Engine, optimize: Optimize, game: []const Path, testing: bool) *Build.Step.Compile {
    const name = if (testing) "editor_test" else "grenville";
    const m = module(b, optimize);
    for (game) |obj| m.addObjectFile(obj);
    if (testing) {
        m.addObjectFile(object(b, engine, optimize, "tests/editor.c", true));
        m.addObjectFile(object(b, engine, optimize, "tests/shared.c", true));
        m.addObjectFile(object(b, engine, optimize, "tests/ground.c", true));
        m.addObjectFile(object(b, engine, optimize, "tests/replay.c", true));
    }
    return link(b, engine, m, name);
}

fn link(b: *Build, engine: Engine, m: *Build.Module, name: []const u8) *Build.Step.Compile {
    m.addObjectFile(engine.sdk.path(b, "lib/libfieldwork_net.a"));
    m.addObjectFile(engine.sdk.path(b, "lib/libfieldwork.a"));
    m.addObjectFile(engine.sdk.path(b, "lib/libfieldwork_tls.a"));
    m.addObjectFile(engine.sdk.path(b, "lib/libSDL3.a"));
    if (b.graph.host.result.os.tag == .macos) {
        m.linkSystemLibrary("objc", .{});
        for ([_][]const u8{ "CoreMedia", "CoreVideo", "Cocoa", "IOKit", "ForceFeedback", "Carbon", "CoreAudio", "AudioToolbox", "AVFoundation", "Foundation", "GameController", "Metal", "QuartzCore" }) |framework|
            m.linkFramework(framework, .{});
        for ([_][]const u8{ "CoreHaptics", "UniformTypeIdentifiers" }) |framework|
            m.linkFramework(framework, .{ .weak = true });
    }
    m.link_libcpp = true;
    const app = b.addExecutable(.{ .name = name, .root_module = m });
    // PIE lets Linux randomize the executable's base address and keeps
    // RAD Debugger 0.9.30 from losing the main module during Vulkan startup.
    if (b.graph.host.result.os.tag == .linux) app.pie = true;
    return app;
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

fn defaultFieldwork(b: *Build) []const u8 {
    // An ignored local link can select a worktree without changing the sibling checkout.
    const mac = b.graph.host.result.os.tag == .macos;
    const preferred = if (mac) "../fieldwork" else "../Fieldwork";
    for ([_][]const u8{ "build/fieldwork", preferred, if (mac) "../Fieldwork" else "../fieldwork" }) |dir| {
        b.build_root.handle.access(b.graph.io, b.pathJoin(&.{ dir, "build.zig" }), .{ .read = true }) catch continue;
        return dir;
    }
    return preferred;
}

pub fn build(b: *Build) void {
    const minimum = @import("build.zig.zon").minimum_zig_version;
    if (comptime @import("builtin").zig_version.order(std.SemanticVersion.parse(minimum) catch unreachable) == .lt)
        @compileError("Grenville requires Zig " ++ minimum ++ " or newer");
    const optimize = b.standardOptimizeOption(.{});
    const repo = b.option([]const u8, "fieldwork", "Fieldwork source checkout") orelse
        b.graph.environ_map.get("FIELDWORK") orelse defaultFieldwork(b);
    const engine = fieldwork(b, repo, optimize);
    const probe = module(b, optimize);
    probe.addObjectFile(object(b, engine, optimize, "tests/sdk.c", false));
    const sdk = link(b, engine, probe, "check-sdk");
    b.step("fieldwork", "Check the Fieldwork SDK and link the required game APIs").dependOn(&sdk.step);

    const game = gameCode(b, engine, optimize, false);
    const app = executable(b, engine, optimize, game, false);
    const installed = b.addInstallArtifact(app, .{});
    const install = b.getInstallStep();
    install.dependOn(&installed.step);
    b.step("all", "Build Grenville and stage its runtime files").dependOn(install);

    const data = b.step("assets", "Stage game assets and shaders");
    for ([_][]const u8{ "assets/audio", "assets/ui", "shaders" }) |dir| {
        const tree = installTree(b, engine.sdk.path(b, "bin").path(b, dir), dir);
        tree.dependOn(engine.check);
        data.dependOn(tree);
    }
    data.dependOn(groundMist(b, engine));
    const assets = installTree(b, b.path("assets"), "assets");
    assets.dependOn(engine.check);
    data.dependOn(assets);
    // Link source directories so an atomic F12 save replaces the tracked file.
    inline for (.{ "maps", "assets" }, .{ "map-source", "character-source" }) |dir, source_link| {
        const source = b.addSystemCommand(&.{ "ln", if (b.graph.host.result.os.tag == .macos) "-sfn" else "-sfnT", b.pathFromRoot(dir), b.getInstallPath(.bin, source_link) });
        source.step.dependOn(&installed.step);
        install.dependOn(&source.step);
    }
    install.dependOn(data);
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
    const check_rigs = b.addSystemCommand(&.{ "python3", "-B", "tests/rigs.py", b.getInstallPath(.bin, "grenville") });
    check_rigs.step.dependOn(install);
    rigs.dependOn(&check_rigs.step);
    const tests = b.step("test", "Check assets, worker physics and the five-wave defense");
    tests.dependOn(rigs);
    tests.dependOn(&sdk.step);
    if (b.option(bool, "compare-physics", "Also check single-threaded physics") orelse false)
        tests.dependOn(&launch(b, &.{ "--test", "--single-threaded" }).step);
    tests.dependOn(&launch(b, &.{"--test"}).step);
    tests.dependOn(&launch(b, &.{"--defense"}).step);

    const audit = b.addSystemCommand(&.{ "python3", "-B" });
    audit.addFileArg(engine.source.path(b, "tools/audit_world.py"));
    for (game) |obj| audit.addFileArg(obj);
    audit.setName("Check checkpoint ownership");
    tests.dependOn(&audit.step);

    const driver = executable(b, engine, optimize, gameCode(b, engine, optimize, true), true);
    const installed_driver = b.addInstallArtifact(driver, .{});
    for ([_][]const u8{ "editor", "replay", "ground" }) |suite| {
        const test_cmd = b.addSystemCommand(&.{ "python3", "-B", b.fmt("tests/{s}.py", .{suite}) });
        test_cmd.step.dependOn(install);
        if (std.mem.eql(u8, suite, "replay")) test_cmd.step.dependOn(&audit.step);
        test_cmd.step.dependOn(&installed_driver.step);
        test_cmd.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
        b.step(b.fmt("test-{s}", .{suite}), b.fmt("Run offscreen {s} tests", .{suite})).dependOn(&test_cmd.step);
    }

    const shared = b.addSystemCommand(&.{ "python3", "-B", "tests/shared.py" });
    shared.step.dependOn(install);
    shared.step.dependOn(&installed_driver.step);
    shared.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    shared.setEnvironmentVariable("FIELDWORK_TOOLS", engine.source.path(b, "zig-out/tools/bin").getPath(b));
    b.step("test-shared", "Check shared F12 edit, play and restart with a dedicated server").dependOn(&shared.step);

    const recording = b.addSystemCommand(&.{ "python3", "-B", "tests/recording.py" });
    recording.step.dependOn(install);
    recording.step.dependOn(&installed_driver.step);
    recording.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    b.step("test-recording", "Verify host recording, recovery and match review over loopback").dependOn(&recording.step);

    const coop = b.addSystemCommand(&.{ "python3", "-B", "tests/coop.py" });
    coop.step.dependOn(install);
    // Only the impairment scenarios need the optional sample's packet proxy.
    for (b.args orelse &.{}) |arg| {
        if (!std.mem.eql(u8, arg, "--impaired") and !std.mem.eql(u8, arg, "--continuity") and
            !std.mem.eql(u8, arg, "--interactions")) continue;
        for ([_][]const u8{ "tests/net_proxy.py", "tests/net_process.py" }) |fixture| {
            const copy = b.addInstallFile(engine.source.path(b, "test").path(b, fixture), fixture);
            coop.step.dependOn(&copy.step);
        }
        break;
    }
    coop.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    coop.addArgs(b.args orelse &.{"1"});
    b.step("test-network", "Run local co-op tests (default one guest)").dependOn(&coop.step);

    imports(b);
    const package = b.addSystemCommand(&.{ "bash", "tools/package.sh", b.getInstallPath(.bin, "") });
    package.addDirectoryArg(engine.source);
    package.addDirectoryArg(engine.sdk.path(b, "bin"));
    package.step.dependOn(install);
    b.step("package", "Validate the map and package Grenville for the host").dependOn(&package.step);
}
