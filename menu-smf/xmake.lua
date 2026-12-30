-- OMR-Menu-SMF: Open Mesh Replacer's menu inside SKSE Menu Framework. A separate, small SKSE plugin.
-- It is NOT part of the main build: run build.bat here (or: xmake f -P . -m release -a x64 -y && xmake build -P .; without "-P ." xmake uses the main project above).
-- No CommonLibSSE and no game address: one DLL for every game version (see src/main.cpp).
set_xmakever('2.8.2')

set_project('OMR-Menu-SMF')
set_version('1.0.7')  -- also OMR_MENU_VERSION_* in src/main.cpp

set_languages('c++23')
set_warnings('all')
add_rules('mode.debug', 'mode.releasedbg', 'mode.release')
set_defaultmode('release')
set_defaultarchs('x64')

target('OMR-Menu-SMF')
    set_kind('shared')
    set_basename('OMR-Menu-SMF')
    add_files('src/*.cpp')
    -- include/: SKSE Menu Framework's header (LGPL-2.1, licenses/). ../src: only OMR_API.h is used.
    -- ../extern: nlohmann/json (MIT), the copy the main build uses.
    add_includedirs('include', '../src', '../extern')
    add_defines('NOMINMAX', 'WIN32_LEAN_AND_MEAN', '_SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING',
                '_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS', '_CRT_SECURE_NO_WARNINGS')
    add_cxxflags('/utf-8', '/EHsc', '/permissive-', { tools = 'cl' })
    add_syslinks('ole32', 'shell32')

    -- release builds: the zip a mod manager installs (dist/release/OMR-Menu-SMF-<version>.zip, and a copy in the archive folder)
    after_build(function (target)
        import('core.project.config')
        import('core.project.project')
        import('lib.detect.find_program')
        if config.get('mode') ~= 'release' then
            return
        end
        local prog, args = nil, {}
        if find_program('py', { check = function (program) os.runv(program, { '-3', '--version' }) end }) then
            prog, args = 'py', { '-3' }
        elseif find_program('python', { check = function (program) os.runv(program, { '--version' }) end }) then
            prog = 'python'
        end
        if not prog then
            cprint('${yellow}warning: Python 3 not found; the zip was not made (run package.py by hand).')
            return
        end
        table.join2(args, { path.join(os.projectdir(), 'package.py'), '--dll', path.absolute(target:targetfile()),
                            '--version', project.version() })
        if os.execv(prog, args, { try = true }) ~= 0 then
            cprint('${yellow}warning: the zip was not made (see package.py above).')
        end
    end)
