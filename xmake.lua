set_xmakever("3.0.0")

-- Plugin metadata (mirrors the old CMakeLists.txt cache variables).
local plugin_author  = "Tpiac"
local plugin_version = "1.4.4.0"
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
        "F4R_DEFAULT_Method=" .. feature.default_method
    )

    add_syslinks("d3d11", "d3d12", "dxgi")

    if feature.has_fsr3 == 1 then
        add_linkdirs("extern/FFX-SDK-DX11/lib")
        add_links(
            "ffx_backend_dx11_x64",
            "ffx_fsr3upscaler_x64",
            "ffx_fsr3_x64",
            "ffx_opticalflow_x64",
            "ffx_frameinterpolation_x64"
        )
    end

    -- Generate XsePluginInfo.cpp and Win32Version.rc from the .in templates
    -- (replaces ConfigureXsePluginInfo.cmake).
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

    -- Route the plugin into the game/mods folder (replaces ConfigureXseOutputPath.cmake).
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
    -- like the old POST_BUILD copy in ConfigureXseOutputPath.cmake.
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
