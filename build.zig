const std = @import("std");
const Build = std.Build;
const Path = Build.LazyPath;
const asset_build = @import("tools/assets_build.zig");
const world_build = @import("tools/world_build.zig");
const Optimize = std.builtin.OptimizeMode;

const Engine = struct { source: Path, sdk: Path, check: *Build.Step, analyze: *Build.Step, draw: *Build.Step, test_draw: *Build.Step, world: world_build.Output, effects: Path, asan_dir: ?[]const u8 = null };

fn fieldwork(b: *Build, repo: []const u8, optimize: Optimize, sanitize: bool) Engine {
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
        if (sanitize) sdk.addArg("-Dsanitize=true");
        return withWorld(b, source, prefix.path(b, "engine"), &sdk.step, analyze, optimize);
    }
    const sdk: Path = if (prebuilt) |prefix|
        .{ .cwd_relative = b.pathFromRoot(prefix) }
    else
        source.path(b, "zig-out/engine");
    const check = b.step("fieldwork-files", "Check the prebuilt Fieldwork files");
    // A launcher-only build can have assets without the SDK libraries.
    const shader_ext = if (b.graph.host.result.os.tag == .macos) "msl" else "spv";
    for ([_][]const u8{
        "lib/libfieldwork.a",
        "lib/libfieldwork_net.a",
        "lib/libfieldwork_tls.a",
        "lib/libSDL3.a",
        "include/fieldwork/game.h",
        "include/fieldwork/geometry_policy.h",
        "include/fieldwork/animator.h",
        "include/fieldwork/surface_layer.h",
        "include/fieldwork/ragdoll.h",
        "include/fieldwork/editor_ragdoll.h",
        "include/fieldwork/interaction.h",
        "include/fieldwork/ik.h",
        "include/fieldwork/features.h",
        "include/fieldwork/map_file.h",
        "include/fieldwork/replay.h",
        "include/fieldwork/replay_contract.h",
        "tools/world_codegen.py",
        "tools/replay_contract.py",
        "tools/zig/world_generate.zig",
        "tools/zig/effects_generate.zig",
        "include/fieldwork/effects.h",
        "tools/zig/reflect_common.zig",
        "include/fieldwork/network.h",
        "include/fieldwork/players.h",
        "include/fieldwork/player_name.h",
        "include/fieldwork/text_edit.h",
        "bin/assets/ui/names/names.fwn",
        "licenses/harfbuzz.txt",
        "licenses/freetype.txt",
        "include/fieldwork/lobby.h",
        "include/fieldwork/match_flow.h",
        "include/fieldwork/nullability.h",
        "include/fieldwork/match_replay.h",
        "include/fieldwork/fw_volume.glsl",
        "include/fieldwork/fw_sun.glsl",
        "include/fieldwork/fw_skylight.glsl",
        "include/fieldwork/volume_noise.glsl",
        "tools/fieldwork-shader",
        "tools/fieldwork-assets",
        "include/SDL3/SDL.h",
        b.fmt("bin/shaders/scene.frag.{s}", .{shader_ext}),
        b.fmt("bin/shaders/shadow_fade.frag.{s}", .{shader_ext}),
        b.fmt("bin/shaders/layer.vert.{s}", .{shader_ext}),
        b.fmt("bin/shaders/layer.frag.{s}", .{shader_ext}),
        b.fmt("bin/shaders/wet_layer.frag.{s}", .{shader_ext}),
        b.fmt("bin/shaders/gtao.frag.{s}", .{shader_ext}),
        b.fmt("bin/shaders/gtao_resolve.frag.{s}", .{shader_ext}),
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
    return withWorld(b, source, sdk, check, analyze, optimize);
}

fn withWorld(b: *Build, source: Path, sdk: Path, check: *Build.Step, analyze: *Build.Step, optimize: Optimize) Engine {
    const translate = world_build.translate(b, b.path("src/simulation.h"), b.graph.host, optimize);
    translate.addIncludePath(sdk.path(b, "include"));
    translate.step.dependOn(check);
    const catalog = world_build.translate(b, b.path("src/catalog.h"), b.graph.host, optimize);
    catalog.addIncludePath(sdk.path(b, "include"));
    catalog.step.dependOn(check);
    const effects = world_build.effects(b, sdk.path(b, "tools"), catalog);
    const world = world_build.generate(b, sdk.path(b, "tools"), translate, "Simulation");
    b.step("world-schema", "Generate the replay schema").dependOn(&b.addInstallFile(world.report, "world.schema").step);
    return .{ .source = source, .sdk = sdk, .check = check, .analyze = analyze, .draw = b.step("verify-draw", "Audit presentation objects"), .test_draw = b.step("verify-test-draw", "Audit verification presentation objects"), .world = world, .effects = effects };
}

fn groundMist(b: *Build, engine: Engine) *Build.Step {
    const ext = if (b.graph.host.result.os.tag == .macos) "msl" else "spv";
    const output = b.fmt("ground_mist.frag.{s}", .{ext});
    const compile = Build.Step.Run.create(b, "Compile Grenville ground mist");
    compile.step.dependOn(engine.check);
    compile.addFileArg(engine.sdk.path(b, "tools/fieldwork-shader"));
    compile.addFileArg(b.path("shaders/ground_mist.frag"));
    const stage = compile.addOutputFileArg(output);
    compile.addArg("--depfile");
    _ = compile.addDepFileOutputArg("includes.d");
    compile.addDirectoryArg(engine.sdk.path(b, "include/fieldwork"));
    return &b.addInstallBinFile(stage, b.pathJoin(&.{ "shaders", output })).step;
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

const schema_sources = &.{ "src/review.c", "src/checks.c" };

// Keep production and test call sites separate. The test driver calls the
// original SDK functions, so neither executable needs linker interposition.
fn object(b: *Build, engine: Engine, optimize: Optimize, name: []const u8, paths: []const []const u8, testing: bool) Path {
    const m = module(b, optimize);
    const driver = std.mem.startsWith(u8, paths[0], "tests/");
    const world = for (paths) |path| {
        if (oneOf(path, schema_sources) or oneOf(path, &.{ "tests/contract.c", "tests/replay.c" })) break true;
    } else false;
    if (driver) m.addIncludePath(b.path("src"));
    const effects = oneOf("src/audio.c", paths) or oneOf("src/effects.c", paths);
    m.addIncludePath(engine.sdk.path(b, "include"));
    if (world) m.addIncludePath(engine.world.include);
    if (effects) m.addIncludePath(engine.effects);
    if (testing) m.addCMacro("FW_VERIFY_WORLD", "1");
    if (testing and !driver) {
        m.addCMacro("fw_game_run_on_display", "test_run_on_display");
        m.addCMacro("fw_window_capture", "test_window_capture");
        m.addCMacro("fw_net_session_stats", "test_net_stats");
        m.addCMacro("fw_pose_solve_two_bone", "test_solve_two_bone");
        m.addCMacro("fw_sound_emit", "test_sound_emit");
    }
    if (engine.asan_dir != null) m.sanitize_c = .full;
    const instrumented = flags.* ++ .{ "-fsanitize=address", "-fno-omit-frame-pointer" };
    m.addCSourceFiles(.{ .files = paths, .flags = if (engine.asan_dir != null) &instrumented else flags });
    // Check each game source once, plus the separate test drivers.
    if (!testing or driver) for (paths) |path| {
        const run = b.addSystemCommand(&.{ "python3", "-B" });
        run.addFileArg(engine.sdk.path(b, "tools/analyze.py"));
        run.addArgs(&.{ "-MMD", "-MT", "analysis", "-MF" });
        _ = run.addDepFileOutputArg("analysis.d");
        if (driver) run.addPrefixedDirectoryArg("-I", b.path("src"));
        run.addPrefixedDirectoryArg("-I", engine.sdk.path(b, "include"));
        if (world)
            run.addPrefixedDirectoryArg("-I", engine.world.include);
        if (effects)
            run.addPrefixedDirectoryArg("-I", engine.effects);
        run.addArgs(flags);
        run.addFileArg(b.path(path));
        run.setName(b.fmt("Analyze {s}", .{path}));
        run.step.dependOn(engine.check);
        engine.analyze.dependOn(&run.step);
    };
    const obj = b.addObject(.{ .name = name, .root_module = m });
    obj.step.dependOn(engine.check);
    return obj.getEmittedBin();
}

fn oneOf(path: []const u8, names: []const []const u8) bool {
    for (names) |name| if (std.mem.eql(u8, path, name)) return true;
    return false;
}

// Zig caches each C file independently within a relocatable object. Keep
// presentation separate for the import audit and only gate the two schema
// consumers on world generation. Test drivers call the original SDK symbols.
fn gameCode(b: *Build, engine: Engine, optimize: Optimize, testing: bool) [4]Path {
    const presentation = &.{ "src/view.c", "src/motion.c", "src/atmosphere.c", "src/characters.c" };
    var dir = b.build_root.handle.openDir(b.graph.io, "src", .{ .iterate = true }) catch @panic("cannot open src");
    defer dir.close(b.graph.io);
    var sources: std.ArrayList([]const u8) = .empty;
    var it = dir.iterate();
    while (it.next(b.graph.io) catch @panic("cannot enumerate src")) |entry| {
        if (entry.kind != .file or !std.mem.endsWith(u8, entry.name, ".c")) continue;
        const path = b.fmt("src/{s}", .{entry.name});
        if (!oneOf(path, presentation) and !oneOf(path, schema_sources))
            sources.append(b.allocator, path) catch @panic("OOM");
    }
    std.mem.sort([]const u8, sources.items, {}, struct {
        fn less(_: void, a: []const u8, c: []const u8) bool {
            return std.mem.lessThan(u8, a, c);
        }
    }.less);
    const scenes = object(b, engine, optimize, "presentation", presentation, testing);
    const draw = b.addSystemCommand(&.{ "python3", "-B" });
    draw.addFileArg(engine.sdk.path(b, "tools/audit_world.py"));
    draw.addArg("--presentation");
    draw.addFileArg(scenes);
    (if (testing) engine.test_draw else engine.draw).dependOn(&draw.step);
    return .{
        object(b, engine, optimize, "game", sources.items, testing),
        scenes,
        object(b, engine, optimize, "schema", schema_sources, testing),
        object(b, engine, optimize, "ragdoll", &.{"tests/ragdoll.c"}, testing),
    };
}

fn executable(b: *Build, engine: Engine, optimize: Optimize, game: [4]Path, testing: bool) *Build.Step.Compile {
    const name = if (testing) "editor_test" else "grenville";
    const m = module(b, optimize);
    for (game) |obj| m.addObjectFile(obj);
    if (testing) {
        m.addObjectFile(object(b, engine, optimize, "editor", &.{"tests/editor.c"}, true));
        m.addObjectFile(object(b, engine, optimize, "probes", &.{"tests/probes.c"}, true));
        m.addObjectFile(object(b, engine, optimize, "gtao", &.{"tests/gtao.c"}, true));
        m.addObjectFile(object(b, engine, optimize, "shared", &.{"tests/shared.c"}, true));
        m.addObjectFile(object(b, engine, optimize, "replay", &.{"tests/replay.c"}, true));
        m.addObjectFile(object(b, engine, optimize, "ground", &.{"tests/ground.c"}, true));
    }
    return link(b, engine, m, name);
}

fn link(b: *Build, engine: Engine, m: *Build.Module, name: []const u8) *Build.Step.Compile {
    if (engine.asan_dir) |dir| {
        m.sanitize_c = .full;
        m.addLibraryPath(.{ .cwd_relative = dir });
        m.linkSystemLibrary("asan", .{ .needed = true, .use_pkg_config = .no });
    }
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

fn imports(b: *Build, engine: Engine) void {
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
            // Conversion mutates the tree after build configuration. Rescan
            // the actual output of this explicit authoring command.
            const refresh = asset_build.pack(b, engine.sdk, "Repack converted models");
            refresh.addArgs(&.{ b.getInstallPath(.bin, "assets.zip"), "--skip", "assets/motion.glb", "assets", "assets" });
            refresh.has_side_effects = true;
            refresh.step.dependOn(&convert.step);
            b.step("reimport", "Convert, validate and install the source art").dependOn(&refresh.step);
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

pub fn build(b: *Build) !void {
    const minimum = @import("build.zig.zon").minimum_zig_version;
    if (comptime @import("builtin").zig_version.order(std.SemanticVersion.parse(minimum) catch unreachable) == .lt)
        @compileError("Grenville requires Zig " ++ minimum ++ " or newer");
    const optimize = b.standardOptimizeOption(.{});
    const repo = b.option([]const u8, "fieldwork", "Fieldwork source checkout") orelse
        b.graph.environ_map.get("FIELDWORK") orelse defaultFieldwork(b);
    const sanitize = b.option(bool, "sanitize", "Check native Linux game and test code with ASan and UBSan") orelse false;
    var engine = fieldwork(b, repo, optimize, sanitize);
    if (sanitize) {
        if (b.graph.host.result.os.tag != .linux) @panic("Grenville's combined ASan and UBSan build requires native Linux");
        const path = std.mem.trim(u8, b.run(&.{ b.graph.zig_exe, "cc", "-print-file-name=libasan.so" }), " \n\r");
        engine.asan_dir = std.fs.path.dirname(path) orelse @panic("Install the native libasan development runtime");
    }
    const probe = module(b, optimize);
    probe.addObjectFile(object(b, engine, optimize, "sdk", &.{"tests/sdk.c"}, false));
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
    // Run the native compressor alongside C compilation and shader staging.
    const pack = asset_build.pack(b, engine.sdk, "Compress Grenville assets");
    pack.step.dependOn(engine.check);
    const zip = asset_build.output(pack, "assets.zip");
    pack.addArgs(&.{ "--skip", "assets/motion.glb" });
    try asset_build.source(b, pack, "assets", "assets");
    data.dependOn(&b.addInstallFileWithDir(zip, .bin, "assets.zip").step);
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
    audit.addFileArg(engine.sdk.path(b, "tools/audit_world.py"));
    audit.addArg("--game");
    for (game) |obj| audit.addFileArg(obj);
    audit.setName("Check checkpoint ownership");
    tests.dependOn(&audit.step);
    tests.dependOn(engine.draw);

    const verified = gameCode(b, engine, optimize, true);
    const driver = executable(b, engine, optimize, verified, true);
    const installed_driver = b.addInstallArtifact(driver, .{});
    const probes = b.addSystemCommand(&.{ "python3", "-B", "tests/probes.py" });
    probes.step.dependOn(install);
    probes.step.dependOn(&installed_driver.step);
    probes.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    // The preview runs as a live session. Fieldwork enables live F12 in Debug.
    probes.setEnvironmentVariable("GREN_PROBE_INSPECTOR", if (optimize == .Debug) "1" else "0");
    if (b.args) |args| probes.addArgs(args);
    b.step("test-probes", "Verify probe reuse and render matched gold previews").dependOn(&probes.step);
    const bench = b.addSystemCommand(&.{ "python3", "-B", "tests/gtao.py" });
    bench.step.dependOn(install);
    bench.step.dependOn(&installed_driver.step);
    bench.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
    if (b.args) |args| bench.addArgs(args);
    b.step("bench-gtao", "Measure Grenville offscreen with GTAO toggled or continuously enabled").dependOn(&bench.step);
    for ([_][]const u8{ "editor", "replay", "ground", "names" }) |suite| {
        const test_cmd = b.addSystemCommand(&.{ "python3", "-B", b.fmt("tests/{s}.py", .{suite}) });
        test_cmd.step.dependOn(install);
        if (std.mem.eql(u8, suite, "replay")) {
            test_cmd.step.dependOn(&audit.step);
            // Instrumented software rendering still needs the full history window.
            if (sanitize) test_cmd.setEnvironmentVariable("GREN_TEST_TIMEOUT", "360");
        }
        test_cmd.step.dependOn(&installed_driver.step);
        test_cmd.setEnvironmentVariable("GRENVILLE_BIN", b.getInstallPath(.bin, ""));
        if (std.mem.eql(u8, suite, "names")) {
            if (b.args) |args| test_cmd.addArgs(args);
        }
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

    const probe_world = module(b, optimize);
    probe_world.addObjectFile(object(b, engine, optimize, "contract", &.{"tests/contract.c"}, false));
    const contract_exe = link(b, engine, probe_world, "replay_contract");
    const smoke = b.addSystemCommand(&.{ "python3", "-B" });
    smoke.addFileArg(engine.sdk.path(b, "tools/replay_contract.py"));
    smoke.addArg("--schema");
    smoke.addFileArg(engine.world.report);
    smoke.addArgs(&.{ "--report", b.getInstallPath(.prefix, "world-test.json"), "--case", "world" });
    smoke.addArtifactArg(contract_exe);
    b.step("test-world", "Check relocation, schema and retained history").dependOn(&smoke.step);
    const contract = b.addSystemCommand(&.{ "python3", "-B" });
    contract.addFileArg(engine.sdk.path(b, "tools/replay_contract.py"));
    contract.addArg("--schema");
    contract.addFileArg(engine.world.report);
    if (b.option([]const u8, "world-baseline", "Previous generated world.schema")) |path| {
        contract.addArg("--baseline");
        contract.addFileArg(.{ .cwd_relative = path });
    }
    contract.addArgs(&.{ "--report", b.getInstallPath(.prefix, "replay-contract.json"), "--case", "world" });
    contract.addArtifactArg(contract_exe);
    contract.addArgs(&.{ "--case", "solo" });
    contract.addFileArg(b.path("tests/replay.py"));
    contract.addArgs(&.{ "--case", "hosted" });
    contract.addFileArg(b.path("tests/recording.py"));
    contract.addArgs(&.{ "--require", "world", "solo", "hosted" });
    contract.addArg("--objects");
    for (verified) |obj| contract.addFileArg(obj);
    // The contract runner changes into a temporary directory for each case.
    contract.setEnvironmentVariable("GRENVILLE_BIN", b.pathFromRoot(b.getInstallPath(.bin, "")));
    contract.step.dependOn(install);
    contract.step.dependOn(&installed_driver.step);
    contract.step.dependOn(&audit.step);
    contract.step.dependOn(engine.test_draw);
    b.step("test-replay-contract", "Verify ownership, relocation, continuation, solo and hosted review").dependOn(&contract.step);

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

    imports(b, engine);
    const package = b.addSystemCommand(&.{ "bash", "tools/package.sh", b.getInstallPath(.bin, "") });
    package.addDirectoryArg(engine.sdk);
    package.step.dependOn(install);
    b.step("package", "Validate the map and package Grenville for the host").dependOn(&package.step);
}
