set_xmakever("3.0.0")

local plugin_author  = "Tpiac"
local plugin_version = "1.5.3.0"
local plugin_license = "GPL-3.0-or-later"

local version_major, version_minor, version_patch, version_tweak =
    plugin_version:match("^(%d+)%.(%d+)%.(%d+)%.(%d+)$")

-- Build variant, replaces the old configure-msvc-ninja-release-{f4r,dlss,fsr3,xess} presets.
option("f4r_variant", function()
    set_default("F4R_Upscaling")
    set_values("F4R_Upscaling", "DLSS", "FSR3", "XeSS")
    set_showmenu(true)
    set_description("Plugin variant (F4R_Upscaling / DLSS / FSR3 / XeSS)")
end)

local variant = os.getenv("F4R_VARIANT") or get_config("f4r_variant") or "F4R_Upscaling"

local variants = {
    F4R_Upscaling = { has_dlss = 1, has_fsr3 = 1, has_xess = 1, has_streamline = 1, default_method = 1 },
    DLSS          = { has_dlss = 1, has_fsr3 = 0, has_xess = 0, has_streamline = 1, default_method = 2 },
    FSR3          = { has_dlss = 0, has_fsr3 = 1, has_xess = 0, has_streamline = 0, default_method = 1 },
    XeSS          = { has_dlss = 0, has_fsr3 = 0, has_xess = 1, has_streamline = 0, default_method = 3 },
}

local feature = variants[variant]
if not feature then
    os.raise("unknown f4r_variant: " .. variant)
end

set_project(variant)
set_version(plugin_version)
set_license(plugin_license)
set_languages("c++latest")
set_toolchains("msvc")
set_arch("x64")
set_runtimes("MD")

set_warnings("none")
set_encodings("utf-8")

add_rules("mode.debug", "mode.release", "mode.releasedbg")
set_defaultmode("releasedbg")

add_cxxflags(
    "/EHsc",
    "/permissive-",
    "/Zc:__cplusplus",
    "/Zc:preprocessor",
    "/FS",
    { force = true }
)

-- Unity build toggle.
-- batchsize is the key xmake's unity_build rule reads (rules/c++/unity_build: extraconf.batchsize).
if os.getenv("COMMONLIB_FEATURE_UNITY_BUILD") == "TRUE" then
    add_rules("c++.unity_build", { batchsize = 16 })
end

-- Feature toggles.
option("commonlib_feature_fmt",   function() set_default(true)  end)
option("commonlib_feature_ini",   function() set_default(true)  end)
option("commonlib_feature_toml",  function() set_default(false) end)
option("commonlib_feature_json",  function() set_default(false) end)
option("commonlib_feature_yaml",  function() set_default(false) end)
option("commonlib_feature_xbyak", function() set_default(false) end)
option("commonlib_runtime_vr",    function() set_default(false) end)
option("commonlib_runtime_og",    function() set_default(true)  end)
option("commonlib_runtime_ng",    function() set_default(true)  end)
option("commonlib_runtime_ae",    function() set_default(true)  end)

-- Pin vcpkg versions to the old vcpkg.json builtin-baseline.
add_requireconfs("vcpkg::*", {
    configs = { baseline = "4702e381dbbd9b54d3f7e1eb565cd8981c1814cd" }
})

add_requires("vcpkg::detours")

includes("lib/CommonLibF4")

target(variant, function()
    set_kind("shared")

    add_deps("CommonLibF4", { public = true })
    add_packages("vcpkg::detours")
    add_files("src/**.cpp")
    add_headerfiles("src/**.hpp")
    set_pcxxheader("src/PCH.hpp")
    add_includedirs(
        "src",
        path.join(os.projectdir(), "build", ".gens", variant),
        "extern/Streamline/include",
        "extern/FFX-SDK-DX11/include",
        "extern/xess"
    )

    add_defines(
        "_WINDOWS",
        "_AMD64_",
        "_UNICODE",
        "UNICODE",
        'F4R_MODULE_NAME="' .. variant .. '"',
        "F4R_HAS_DLSS=" .. feature.has_dlss,
        "F4R_HAS_FSR3=" .. feature.has_fsr3,
        "F4R_HAS_XESS=" .. feature.has_xess,
        "F4R_HAS_STREAMLINE=" .. feature.has_streamline,
        "F4R_DEFAULT_METHOD=" .. feature.default_method
    )

    add_syslinks("d3d11", "dxgi")

    if feature.has_fsr3 == 1 then
        add_linkdirs("extern/FFX-SDK-DX11/lib")
        add_links(
            "ffx_backend_dx11_x64",
            "ffx_fsr3upscaler_x64",
            "ffx_fsr3_x64"
        )
    end

    if feature.has_streamline == 1 then
        add_linkdirs("extern/Streamline/lib")
        add_links("d3d12", "sl.interposer")
        add_syslinks("delayimp")
        add_shflags("/DELAYLOAD:sl.interposer.dll", { force = true })
    elseif feature.has_xess == 1 then
        add_links("d3d12")
    end

    -- Generate XsePluginInfo.cpp and Win32Version.rc from the .in templates
    on_load(function(target)
        local variables = {
            COMMONLIB_PLUGIN_NAME = variant,
            COMMONLIB_PLUGIN_AUTHOR = plugin_author,
            COMMONLIB_PLUGIN_VERSION = plugin_version,
            COMMONLIB_PLUGIN_LICENSE = plugin_license,
            COMMONLIB_PLUGIN_DESCRIPTION = variant,
            COMMONLIB_PLUGIN_COMMENTS = "",
            COMMONLIB_PLUGIN_COPYRIGHT_YEAR = os.date("%Y"),
            PROJECT_VERSION_MAJOR = version_major,
            PROJECT_VERSION_MINOR = version_minor,
            PROJECT_VERSION_PATCH = version_patch,
            PROJECT_VERSION_TWEAK = version_tweak,
            CMAKE_SHARED_LIBRARY_SUFFIX = ".dll"
        }

        local generated = path.join(os.projectdir(), "build", ".gens", variant)
        local templates = {
            { "XsePluginInfo.cpp.in", "XsePluginInfo.cpp" },
            { "Win32Version.rc.in", "Win32Version.rc" }
        }
        for _, pair in ipairs(templates) do
            local source = path.join("lib/CommonLibF4/assets/build", pair[1])
            local content = io.readfile(source)
            for name, value in pairs(variables) do
                content = content:gsub("@" .. name .. "@", tostring(value))
            end
            local output = path.join(generated, pair[2])
            if not os.isfile(output) or io.readfile(output) ~= content then
                os.mkdir(path.directory(output))
                io.writefile(output, content)
            end
            target:add("files", output)
        end
    end)

    before_build(function(target)
        local function f4r_shader_profile(basename)
            local suffix = basename:sub(-2)
            if suffix == "PS" then
                return "ps_5_0"
            elseif suffix == "CS" then
                return "cs_5_0"
            elseif suffix == "VS" then
                return "vs_5_0"
            elseif basename == "MVFix" or basename == "RCAS" then
                return "cs_5_0"
            end
            os.raise("cannot determine shader profile for: " .. basename)
        end

        local function f4r_shader_symbol(basename)
            local stem = basename
            local suffix = basename:sub(-2)
            if suffix == "PS" or suffix == "CS" or suffix == "VS" then
                stem = basename:sub(1, -3)
            end
            return "k" .. stem
        end

        -- Lua generator instead of `fxc /Fh /Vn`: the output must live in
        -- namespace F4R_Upscaling, carry a matching k<Name>Size, and be `inline`
        -- (one copy per program across unity-build translation units).
        local function f4r_write_shader_header(output, symbol, bytes)
            local chunks = {}
            table.insert(chunks, "#pragma once\n\n")
            table.insert(chunks, "namespace F4R_Upscaling\n{\n")
            table.insert(chunks, "\tinline const unsigned char " .. symbol .. "[] = {\n")
            for i = 1, #bytes, 16 do
                local line = "\t\t"
                local last_index = math.min(i + 15, #bytes)
                for j = i, last_index do
                    if j < #bytes then
                        line = line .. string.format("0x%02X, ", bytes:byte(j))
                    else
                        line = line .. string.format("0x%02X", bytes:byte(j))
                    end
                end
                table.insert(chunks, line .. "\n")
            end
            table.insert(chunks, "\t};\n")
            table.insert(chunks, "\tinline const unsigned int " .. symbol .. "Size = sizeof(" .. symbol .. ");\n")
            table.insert(chunks, "}\n")
            io.writefile(output, table.concat(chunks), {encoding = "binary"})
        end

        local function f4r_sdk_version(file, arch)
            local version = file:match("[/\\](%d+%.%d+%.%d+%.%d+)[/\\]" .. arch .. "[/\\]fxc%.exe$")
            local parts = {}
            for part in (version or ""):gmatch("%d+") do
                table.insert(parts, tonumber(part))
            end
            return parts
        end

        local function f4r_compare_sdk(a, b, arch)
            local version_a = f4r_sdk_version(a, arch)
            local version_b = f4r_sdk_version(b, arch)
            for i = 1, math.max(#version_a, #version_b) do
                local left = version_a[i] or 0
                local right = version_b[i] or 0
                if left ~= right then
                    return left < right
                end
            end
            return a < b
        end

        local function f4r_find_fxc(target)
            local env_fxc = os.getenv("F4R_FXC")
            if env_fxc and env_fxc ~= "" then
                if os.isfile(env_fxc) then
                    return env_fxc
                end
                os.raise("F4R_FXC is set but the file does not exist: " .. env_fxc)
            end

            local arch = target:arch()
            local tried = {}

            local msvc = target:toolchain("msvc")
            if msvc then
                local vcvars = msvc:config("vcvars")
                if vcvars and vcvars.WindowsSdkDir and vcvars.WindowsSDKVersion then
                    local toolchain_fxc = path.join(vcvars.WindowsSdkDir, "bin", vcvars.WindowsSDKVersion, arch, "fxc.exe")
                    if os.isfile(toolchain_fxc) then
                        return toolchain_fxc
                    end
                    table.insert(tried, "msvc toolchain: " .. toolchain_fxc .. " (missing)")
                else
                    table.insert(tried, "msvc toolchain: WindowsSdkDir/WindowsSDKVersion not exposed")
                end
            else
                table.insert(tried, "msvc toolchain: not loaded")
            end

            local candidates = {}
            local kitsroot = nil
            try
            {
                function()
                    local output = os.iorunv("reg", {
                        "query",
                        [[HKLM\SOFTWARE\Microsoft\Windows Kits\Installed Roots]],
                        "/v",
                        "KitsRoot10"
                    })
                    kitsroot = output:match("KitsRoot10%s+REG_SZ%s+([^\r\n]+)")
                end,
                catch
                {
                    function(errors)
                    end
                }
            }
            if kitsroot then
                kitsroot = kitsroot:gsub("%s+$", "")
                local hits = 0
                for _, candidate in ipairs(os.files(path.join(kitsroot, "bin", "10.*", arch, "fxc.exe"))) do
                    table.insert(candidates, candidate)
                    hits = hits + 1
                end
                table.insert(tried, "registry KitsRoot10: " .. kitsroot .. " (" .. hits .. " fxc matches)")
            else
                table.insert(tried, "registry KitsRoot10: not readable")
            end

            local sdk_dir = os.getenv("WindowsSdkDir")
            if sdk_dir and sdk_dir ~= "" then
                local sdk_version = os.getenv("WindowsSDKVersion")
                if sdk_version and sdk_version ~= "" then
                    table.insert(candidates, path.join(sdk_dir, "bin", sdk_version, arch, "fxc.exe"))
                end
                for _, candidate in ipairs(os.files(path.join(sdk_dir, "bin", "10.*", arch, "fxc.exe"))) do
                    table.insert(candidates, candidate)
                end
                table.insert(tried, "WindowsSdkDir: " .. sdk_dir)
            else
                table.insert(tried, "WindowsSdkDir: not set")
            end

            local found = {}
            for _, candidate in ipairs(candidates) do
                if os.isfile(candidate) then
                    table.insert(found, candidate)
                end
            end
            if #found > 0 then
                table.sort(found, function(a, b) return f4r_compare_sdk(a, b, arch) end)
                return found[#found]
            end

            if msvc then
                local runenvs = msvc:runenvs()
                local env_path = runenvs and (runenvs.PATH or runenvs.Path)
                if env_path then
                    local program = import("lib.detect.find_program")("fxc", {
                        envs = runenvs,
                        check = function(candidate) return true end
                    })
                    if program then
                        if not program:match("%.exe$") then
                            program = program .. ".exe"
                        end
                        return program
                    end
                    table.insert(tried, "PATH: fxc not found")
                end
            end

            os.raise("fxc.exe not found.\nTried:\n  " .. table.concat(tried, "\n  ") .. "\nInstall the Windows SDK, or set F4R_FXC to a valid fxc.exe.")
        end

        local generated = path.join(os.projectdir(), "build", ".gens", variant, "Shaders")
        os.mkdir(generated)
        local fxc = f4r_find_fxc(target)
        local shader_dir = path.join(os.projectdir(), "shaders")
        local newest_source = 0
        for _, pattern in ipairs({ "*.hlsl", "*.hlsli" }) do
            for _, source in ipairs(os.files(path.join(shader_dir, pattern))) do
                newest_source = math.max(newest_source, os.mtime(source))
            end
        end
        for _, hlsl in ipairs(os.files(path.join(shader_dir, "*.hlsl"))) do
            local basename = path.basename(hlsl)
            local output = path.join(generated, basename .. ".hpp")
            if not os.isfile(output) or os.mtime(output) < newest_source then
                local cso = path.join(generated, basename .. ".cso")
                os.runv(fxc, {
                    "/nologo",
                    "/T",
                    f4r_shader_profile(basename),
                    "/E",
                    "main",
                    "/O3",
                    "/Fo",
                    cso,
                    hlsl
                })
                local bytes = io.readfile(cso, {encoding = "binary"})
                f4r_write_shader_header(output, f4r_shader_symbol(basename), bytes)
                os.rm(cso)
            end
        end
    end)

    on_config(function(target)
        if os.getenv("XSE_FO4_MODS_PATH") then
            target:set("installdir", path.join(os.getenv("XSE_FO4_MODS_PATH"), target:name()))
        elseif os.getenv("XSE_FO4_GAME_PATH") then
            target:set("installdir", path.join(os.getenv("XSE_FO4_GAME_PATH"), "Data"))
        end
        target:add("installfiles", target:targetfile(), { prefixdir = "F4SE/Plugins" })
        target:add("installfiles", target:symbolfile(), { prefixdir = "F4SE/Plugins" })
    end)

    -- Only the F4SE/Plugins payload is installed, not the default bin/include/lib trees.
    on_install(function(target)
        import("target.action.install")(target, {
            binaries = false,
            headers = false,
            libraries = false,
            packages = false
        })
    end)

    -- XSE_FO4_DO_PARENT_COPY: drop the binaries next to the project,
    after_build(function(target)
        if os.getenv("XSE_FO4_DO_PARENT_COPY") then
            local destination = path.join(os.projectdir(), "..")
            os.cp(target:targetfile(), destination)
            local symbolfile = target:symbolfile()
            if symbolfile and os.isfile(symbolfile) then
                os.cp(symbolfile, destination)
            end
        end
    end)
end)
