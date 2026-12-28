-- Open Mesh Replacer: one DLL for Skyrim SE 1.5.97 and AE 1.6.x. Normally built with build.bat, which first downloads
-- the pinned CommonLibSSE-NG into lib/commonlibsse-ng.
set_xmakever('3.0.1')

if not os.isfile(path.join(os.scriptdir(), 'lib', 'commonlibsse-ng', 'xmake.lua')) then
    raise('lib/commonlibsse-ng is missing: run build.bat once, it downloads the pinned revision')
end
includes('lib/commonlibsse-ng')

set_project('OpenMeshReplacer')
set_version('0.5.3')  -- also in src/plugin.h
set_license('GPL-3.0')

set_languages('c++23')
set_warnings('allextra')
set_policy('package.requires_lock', true)  -- xmake-requires.lock

add_rules('mode.debug', 'mode.releasedbg', 'mode.release')

-- CommonLibSSE-NG switches Skyrim VR on by default. OMR does not support VR, and VR needs headers that are not downloaded.
option('skyrim_se')
    set_default(true)
option_end()
option('skyrim_ae')
    set_default(true)
option_end()
option('skyrim_vr')
    set_default(false)
option_end()

target('OpenMeshReplacer')
    add_deps('commonlibsse-ng')

    -- After a build this rule installs into XSE_TES5_MODS_PATH\OpenMeshReplacer (or XSE_TES5_GAME_PATH\Data) when that
    -- environment variable is set, else into the folder below. build.bat clears both variables.
    set_installdir(path.join(os.scriptdir(), 'dist', 'OpenMeshReplacer'))
    add_rules('commonlibsse-ng.plugin', {
        name        = 'OpenMeshReplacer',
        author      = 'Aboda7m',
        description = 'Open Mesh Replacer'
    })

    add_files('src/**.cpp')
    add_headerfiles('src/**.h')
    add_includedirs('src', 'extern')
    set_pcxxheader('src/pch.h')
    add_defines('ENABLE_SKYRIM_SE', 'ENABLE_SKYRIM_AE')

    -- the optional PrismaUI menu, the keep list and the examples (never loaded by OMR), in the Data layout
    add_installfiles('view/(OpenMeshReplacer/**)', { prefixdir = 'PrismaUI/views' })
    add_installfiles('keep/*.json', { prefixdir = 'SKSE/Plugins/OpenMeshReplacer/Keep' })
    add_installfiles('docs/examples/*.json', { prefixdir = 'SKSE/Plugins/OpenMeshReplacer/Examples' })
target_end()
