set_xmakever('3.0.1')

-- Built through ClibDT, which points CLIBDT_COMMONLIB_SOURCE at the CommonLib
-- pinned in clibdt-project.json and passes the runtime options.
local commonlib = os.getenv('CLIBDT_COMMONLIB_SOURCE')
if not commonlib or #commonlib == 0 then
    raise('CLIBDT_COMMONLIB_SOURCE is not set: compile this project with ClibDT')
end
includes(path.join(commonlib, 'xmake.lua'))

set_project('CinematicIntro')
set_version(os.getenv('CLIBDT_PROJECT_VERSION') or '1.0.0')
set_license('GPL-3.0')

set_languages('c++23')
set_warnings('allextra')
set_policy('package.requires_lock', true)
set_toolset('msvc', 'ninja')

add_rules('mode.debug', 'mode.release', 'mode.releasedbg')

-- ImGui draws the video quad, the fades and the built-in skip prompt.
-- Only the DX11 renderer backend is used: input comes from the game's own
-- input dispatch, never from a WndProc hook.
add_requires('imgui v1.92.9', { configs = { dx11 = true } })

-- ClibDT path adapter: absolute PCH path, avoids MAX_PATH in generated paths.
target('commonlibsse-ng')
    before_config(function(target)
        local header = target:pcheaderfile('cxx')
        if header then target:pcheaderfile_set('cxx', path.absolute(header)) end
    end)
target_end()

target('CinematicIntro')
    add_deps('commonlibsse-ng')
    add_packages('imgui')

    local runtime = 'se_ae'
    if has_config('skyrim_vr') then runtime = 'vr'
    elseif has_config('skyrim_ae') and not has_config('skyrim_se') then runtime = 'ae'
    elseif has_config('skyrim_se') and not has_config('skyrim_ae') then runtime = 'se' end

    add_rules('commonlibsse-ng.plugin', {
        name        = 'CinematicIntro',
        author      = 'Alaxouche',
        description = os.getenv('CLIBDT_PROJECT_DESCRIPTION') or '',
        runtime     = runtime
    })

    add_files('src/**.cpp')
    add_headerfiles('src/**.h')
    add_includedirs('src', 'include')
    set_pcxxheader('src/pch.h')

    add_defines('NOMINMAX', 'WIN32_LEAN_AND_MEAN')
    add_syslinks('d3d11', 'dxgi', 'mfplat', 'mfuuid', 'ole32', 'oleaut32')

    -- Keep a .pdb next to the .dll so crash loggers can resolve our frames.
    set_symbols('debug')
    set_strip('none')
target_end()
