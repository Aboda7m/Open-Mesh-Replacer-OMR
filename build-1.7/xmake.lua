-- Open Mesh Replacer for Skyrim 1.7.99 and newer: the same sources as the main build (../src), compiled against CommonLibSSE-GG
-- (MIT) instead of CommonLibSSE-NG. Built with ..\build_1.7.bat, which downloads and corrects the library first.
-- OMR_SKYRIM_17=1 is the only switch for code that differs. Nothing of the 1.6 build is used for output or changed.
set_xmakever('3.0.1')
if not os.isfile(path.join(os.scriptdir(), '..', 'lib', 'commonlibsse-gg', 'xmake.lua')) then
    raise('lib/commonlibsse-gg is missing: run build_1.7.bat, it downloads the pinned revision')
end
includes('../lib/commonlibsse-gg')

set_project('OpenMeshReplacer')
set_license('GPL-3.0')
set_languages('c++23')
set_warnings('allextra')
add_rules('mode.debug', 'mode.releasedbg', 'mode.release')

-- AE only: 1.7.99 / 1.7.104 are AE runtimes in CommonLibSSE-GG. No SE, no VR.
option('skyrim_se')
    set_default(false)
option_end()
option('skyrim_ae')
    set_default(true)
option_end()
option('skyrim_vr')
    set_default(false)
option_end()

-- CommonLibSSE-GG pins spdlog v1.16.0: the version of the main build is used instead.
add_requireconfs('spdlog', { version = 'v1.15.2', override = true })

target('OpenMeshReplacer')
    add_deps('commonlibsse-ng')  -- the target name inside lib/commonlibsse-gg

    on_load(function (target)
        -- version: the main build's set_version() literal, read here, never written twice
        local text    = io.readfile(path.join(target:scriptdir(), '..', 'xmake.lua')) or ''
        local version = text:match("set_version%('(%d+%.%d+%.%d+)'%)")
        if not version then
            raise("no set_version('x.y.z') found in the main xmake.lua")
        end
        target:set('version', version)

        -- the plugin rule installs into XSE_TES5_MODS_PATH\<name> (else XSE_TES5_GAME_PATH\Data): only build-1.7\out is
        -- allowed, so the 1.6 mod folder and the game never get this DLL
        local function same(a, b)
            return path.normalize(path.absolute(a)):lower() == path.normalize(path.absolute(b)):lower()
        end
        local mods = os.getenv('XSE_TES5_MODS_PATH') or ''
        local out  = path.join(target:scriptdir(), 'out')
        if (mods ~= '' and not same(mods, out)) or (mods == '' and (os.getenv('XSE_TES5_GAME_PATH') or '') ~= '') then
            raise('the 1.7 DLL installs only into ' .. out .. ': build it with build_1.7.bat')
        end

        -- own build folder: xmake's default is the folder it is started from, which would overwrite the 1.6 build's
        -- objects, its commonlibsse-ng.lib and its DLL
        if not same(path.directory(path.directory(path.directory(path.directory(target:targetdir())))),
                    target:scriptdir()) then
            raise('the 1.7 build must use build-1.7\\build (this one: ' .. target:targetdir() .. '): use build_1.7.bat')
        end
    end)

    add_rules('commonlibsse-ng.plugin', {
        name        = 'OpenMeshReplacer',
        author      = 'Aboda7m',
        description = 'Open Mesh Replacer (Skyrim 1.7)'
    })
    set_installdir(path.join(os.scriptdir(), 'out', 'OpenMeshReplacer'))

    add_files('../src/**.cpp')
    add_headerfiles('../src/**.h')
    add_includedirs('../src', '../extern')
    set_pcxxheader('../src/pch.h')

    add_defines('ENABLE_SKYRIM_AE', 'OMR_SKYRIM_17=1')
target_end()
