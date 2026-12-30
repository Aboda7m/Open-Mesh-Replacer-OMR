# Open Mesh Replacer: the Skyrim 1.7 DLL. Started by build_1.7.bat in the folder above.
# It downloads the pinned CommonLibSSE-GG once, corrects two things in it, and builds the same sources as build.bat.
# Everything goes to build-1.7\build and build-1.7\out; the 1.6 build is not touched.
$ErrorActionPreference = "Stop"
$dir  = $PSScriptRoot
$root = Split-Path -Parent $dir

$xmake = Get-Command xmake -ErrorAction SilentlyContinue
if (-not $xmake) { throw "xmake was not found on PATH. Get it from https://xmake.io" }
$m = [regex]::Match([IO.File]::ReadAllText((Join-Path $root "xmake.lua")), "set_version\('(\d+\.\d+\.\d+)'\)")
if (-not $m.Success) { throw "no set_version('x.y.z') in xmake.lua" }
$version = $m.Groups[1].Value

# ---- CommonLibSSE-GG, pinned, downloaded once (lib\commonlibsse-gg is not tracked by git)
$commit = "5507da62fef3853b15e6285f9a758b17c58f95b7"
$gg     = Join-Path $root "lib\commonlibsse-gg"
$stamp  = Join-Path $gg ".omr-commit"
$have   = $(if (Test-Path -LiteralPath $stamp) { ([IO.File]::ReadAllText($stamp)).Trim() } else { "" })
if ($have -ne $commit) {
    Write-Host "Downloading CommonLibSSE-GG $($commit.Substring(0, 7)) into lib\commonlibsse-gg (once)"
    $zip = Join-Path ([IO.Path]::GetTempPath()) "commonlibsse-gg-$commit.zip"
    $tmp = Join-Path ([IO.Path]::GetTempPath()) "commonlibsse-gg-$commit"
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        $ProgressPreference = "SilentlyContinue"
        Invoke-WebRequest -UseBasicParsing "https://github.com/eddoursul/CommonLibSSE-GG/archive/$commit.zip" -OutFile $zip -ErrorAction Stop
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction Stop }
        Expand-Archive -LiteralPath $zip -DestinationPath $tmp -ErrorAction Stop
        if (Test-Path -LiteralPath $gg) { Remove-Item -LiteralPath $gg -Recurse -Force -ErrorAction Stop }
        New-Item -ItemType Directory -Force -Path $gg -ErrorAction Stop | Out-Null
        # only what the build needs
        foreach ($n in @("include", "src", "res", "xmake.lua", "LICENSE", "README.md")) {
            Copy-Item -LiteralPath (Join-Path $tmp "CommonLibSSE-GG-$commit\$n") -Destination $gg -Recurse -Force -ErrorAction Stop
        }
        [IO.File]::WriteAllText($stamp, $commit)
        Remove-Item -LiteralPath $tmp, $zip -Recurse -Force -ErrorAction SilentlyContinue
    } catch { throw "Download failed: $_" }
}

# ---- first correction to the library: TESObjectREFR declares a Skyrim VR virtual (Unk_8C) in SE / AE builds too, which moves
# every later virtual by one slot (IsDead, IsInCombat, ...). Applied once; src\compat\Skyrim17.h
# refuses to compile without it.
$refr = Join-Path $gg "include\RE\T\TESObjectREFR.h"
$text = [IO.File]::ReadAllText($refr)
if (-not $text.Contains("PPR_FIXED_REFR_VTABLE")) {
    $hits = [regex]::Matches($text, "(?m)^[ \t]*SKYRIM_REL_VR_VIRTUAL void[ \t]+Unk_8C\(void\);[^\r\n]*")
    if ($hits.Count -ne 1) { throw "lib\commonlibsse-gg: Unk_8C not found exactly once in TESObjectREFR.h; delete lib\commonlibsse-gg and build again" }
    $nl   = $(if ($text.Contains("`r`n")) { "`r`n" } else { "`n" })
    $new  = "#define PPR_FIXED_REFR_VTABLE 1$nl#if defined(EXCLUSIVE_SKYRIM_VR)  // OMR: not a slot in SE / AE$nl" + $hits[0].Value + "$nl#endif"
    [IO.File]::WriteAllText($refr, $text.Substring(0, $hits[0].Index) + $new + $text.Substring($hits[0].Index + $hits[0].Length))
    Write-Host "lib\commonlibsse-gg: TESObjectREFR vtable corrected"
}

# ---- second correction: hkStringPtr::data() clears the flag bit with a 32-bit mask, which also clears the upper half of the
# pointer. OMR does not read Havok strings today; corrected anyway.
$hkstr = Join-Path $gg "src\RE\H\hkStringPtr.cpp"
$text  = [IO.File]::ReadAllText($hkstr)
$bad   = "reinterpret_cast<std::uintptr_t>(_data) & ~kManaged)"
$good  = "reinterpret_cast<std::uintptr_t>(_data) & ~static_cast<std::uintptr_t>(kManaged))"
if (-not $text.Contains($good)) {
    if ([regex]::Matches($text, [regex]::Escape($bad)).Count -ne 1) { throw "lib\commonlibsse-gg: the flag mask was not found exactly once in hkStringPtr.cpp; delete lib\commonlibsse-gg and build again" }
    [IO.File]::WriteAllText($hkstr, $text.Replace($bad, $good))
    Write-Host "lib\commonlibsse-gg: hkStringPtr pointer mask corrected"
}

# ---- never into a mod manager or the game: the plugin rule installs into build-1.7\out (for this process only)
$out   = Join-Path $dir "out"
$dll   = Join-Path $out "OpenMeshReplacer\SKSE\Plugins\OpenMeshReplacer.dll"
$build = Join-Path $dir "build"
if (Test-Path -LiteralPath $dll) { Remove-Item -LiteralPath $dll -Force }
$env:XSE_TES5_MODS_PATH = $out
Remove-Item Env:XSE_TES5_GAME_PATH -ErrorAction SilentlyContinue

# ---- the version in xmake's generated files. build-1.7\xmake.lua reads set_version from the main xmake.lua, but xmake writes
# it into these two files only when it configures this project again, and a change in the main xmake.lua does not make it
# do that. Stale files are corrected here; xmake then compiles them again.
$gens = Join-Path $dir "build\.gens\OpenMeshReplacer\windows\x64\release"
$v    = $version.Split('.')
foreach ($name in @("commonlib-plugin.rc", "commonlibsse-ng-plugin.cpp")) {
    $file = Join-Path $gens $name
    if (-not (Test-Path -LiteralPath $file)) { continue }
    $text = [IO.File]::ReadAllText($file)
    $new  = [regex]::Replace($text, 'FILEVERSION \d+, \d+, \d+, 0', "FILEVERSION $($v[0]), $($v[1]), $($v[2]), 0")
    $new  = [regex]::Replace($new, '"FileVersion", "\d+\.\d+\.\d+\.0"', "`"FileVersion`", `"$version.0`"")
    $new  = [regex]::Replace($new, '\.Version = \{ \d+, \d+, \d+, 0 \}', ".Version = { $($v[0]), $($v[1]), $($v[2]), 0 }")
    if ($new -ne $text) {
        [IO.File]::WriteAllText($file, $new)
        Write-Host "build-1.7: $name still had an older version; set to $version"
    }
}

Write-Host "Skyrim 1.7 DLL $version (the first build also compiles CommonLibSSE-GG: several minutes)"
$ErrorActionPreference = "Continue"  # xmake writes progress to stderr
Push-Location $dir
& $xmake.Source f -P $dir -o $build -y -p windows -a x64 -m release --skyrim_se=n --skyrim_ae=y --skyrim_vr=n
if ($LASTEXITCODE -eq 0) { & $xmake.Source build -P $dir -y OpenMeshReplacer }
$ok = $LASTEXITCODE -eq 0
Pop-Location
$built = Join-Path $build "windows\x64\release\OpenMeshReplacer.dll"
if (-not $ok -or -not (Test-Path -LiteralPath $built)) { Write-Host "The 1.7 DLL did not build."; exit 1 }
# the plugin rule copies the DLL only when it was linked again
if (-not (Test-Path -LiteralPath $dll)) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dll) | Out-Null
    Copy-Item -LiteralPath $built -Destination $dll -Force
}
Write-Host ""
Write-Host "DLL: build-1.7\out\OpenMeshReplacer\SKSE\Plugins\OpenMeshReplacer.dll"
exit 0
